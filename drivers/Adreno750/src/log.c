/* Non-blocking asynchronous ring-buffer kernel logger to C:\Users\Public\adreno750.log.
 * Caller threads (submit/alloc/DPC/process teardown) NEVER perform synchronous disk I/O:
 * LogPrint() copies into a 256 KiB non-paged circular buffer under a microsecond spinlock
 * (safe at PASSIVE_LEVEL and DISPATCH_LEVEL) and wakes a low-priority background flusher. */
#include "adreno740.h"
#include <stdarg.h>

#define A740_LOG_MAX_BYTES   (4u * 1024u * 1024u)
#define A740_LOG_RING_BYTES  (256u * 1024u)
#define A740_LOG_RING_MASK   (A740_LOG_RING_BYTES - 1u)
#define A740_LOG_CHUNK_BYTES (16u * 1024u)

static HANDLE         g_File = NULL;
static ULONGLONG      g_LogBytes = 0;
static KSPIN_LOCK     g_RingLock;
static BOOLEAN        g_LogInit = FALSE;
static PUCHAR         g_RingBuf = NULL;
static ULONG          g_RingHead = 0; /* consumer index */
static ULONG          g_RingTail = 0; /* producer index */
static volatile LONG  g_LogDropped = 0;
static KEVENT         g_LogWakeEvent;
static KEVENT         g_LogFlushEvent;
static KEVENT         g_LogStopEvent;
static volatile LONG  g_LogFlushRequested = 0;
static PETHREAD       g_LogThread = NULL;
/* Synchronous early-boot log path: opens/writes/flushes/closes per call so no
 * handle is held across autochk, and logs survive an immediate hard hang/reset. */
static KMUTEX         g_SyncFileLock;
static BOOLEAN        g_SyncLockInit = FALSE;
static volatile LONG  g_SyncFileUsed = 0;
static BOOLEAN        g_SyncPrimaryStarted = FALSE;

static VOID LogRingAppend(PCSTR Text, SIZE_T Length)
{
    KIRQL oldIrql;

    if (!g_LogInit || Length == 0 || KeGetCurrentIrql() > DISPATCH_LEVEL) {
        return;
    }
    KeAcquireSpinLock(&g_RingLock, &oldIrql);
    if (g_RingBuf != NULL) {
        ULONG used = (g_RingTail - g_RingHead) & A740_LOG_RING_MASK;
        ULONG freeSpace = (A740_LOG_RING_BYTES - 1u) - used;
        if (Length <= freeSpace) {
            ULONG first = A740_LOG_RING_BYTES - (g_RingTail & A740_LOG_RING_MASK);
            if (first > (ULONG)Length) {
                first = (ULONG)Length;
            }
            RtlCopyMemory(g_RingBuf + (g_RingTail & A740_LOG_RING_MASK), Text, first);
            if ((ULONG)Length > first) {
                RtlCopyMemory(g_RingBuf, Text + first, (ULONG)Length - first);
            }
            g_RingTail = (g_RingTail + (ULONG)Length) & A740_LOG_RING_MASK;
        } else {
            InterlockedIncrement(&g_LogDropped);
        }
    }
    KeReleaseSpinLock(&g_RingLock, oldIrql);
}

static ULONG LogRingDrainChunk(PUCHAR Dst, ULONG Cap)
{
    KIRQL oldIrql;
    ULONG avail, take, first;

    KeAcquireSpinLock(&g_RingLock, &oldIrql);
    if (g_RingBuf == NULL) {
        KeReleaseSpinLock(&g_RingLock, oldIrql);
        return 0u;
    }
    avail = (g_RingTail - g_RingHead) & A740_LOG_RING_MASK;
    take = (avail < Cap) ? avail : Cap;
    if (take > 0u) {
        first = A740_LOG_RING_BYTES - (g_RingHead & A740_LOG_RING_MASK);
        if (first > take) {
            first = take;
        }
        RtlCopyMemory(Dst, g_RingBuf + (g_RingHead & A740_LOG_RING_MASK), first);
        if (take > first) {
            RtlCopyMemory(Dst + first, g_RingBuf, take - first);
        }
        g_RingHead = (g_RingHead + take) & A740_LOG_RING_MASK;
    }
    KeReleaseSpinLock(&g_RingLock, oldIrql);
    return take;
}

static VOID LogWriteFileBytes(const UCHAR *Buf, ULONG Len)
{
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER off;

    if (g_File == NULL || Len == 0u || g_LogBytes >= A740_LOG_MAX_BYTES) {
        return;
    }
    if (g_LogBytes + Len > A740_LOG_MAX_BYTES) {
        Len = (ULONG)(A740_LOG_MAX_BYTES - g_LogBytes);
        if (Len == 0u) {
            return;
        }
    }
    off.QuadPart = (LONGLONG)g_LogBytes;
    if (NT_SUCCESS(ZwWriteFile(g_File, NULL, NULL, NULL, &iosb, (PVOID)Buf, Len, &off, NULL))) {
        g_LogBytes += iosb.Information;
    }
}

static BOOLEAN LogIsAutoChkComplete(VOID)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE hEvt = NULL;

    /* services.exe creates SC_AutoStartComplete only after smss.exe finishes
     * BootExecute (autochk.exe). Checking for this event guarantees Adreno740.sys
     * holds zero open handles on C: while autochk locks the volume to clear any
     * NTFS dirty bit, while succeeding immediately on post-boot driver reloads. */
    RtlInitUnicodeString(&name, L"\\BaseNamedObjects\\SC_AutoStartComplete");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenEvent(&hEvt, SYNCHRONIZE, &oa))) {
        ZwClose(hEvt);
        return TRUE;
    }
    return FALSE;
}

static VOID LogRotatePrevious(VOID)
{
    UNICODE_STRING curName;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hOld = NULL;
    static const WCHAR kPrevName[] = L"\\??\\C:\\Users\\Public\\adreno750.prev.log";
    UCHAR buf[sizeof(FILE_RENAME_INFORMATION) + sizeof(kPrevName)];
    PFILE_RENAME_INFORMATION ri = (PFILE_RENAME_INFORMATION)buf;

    RtlInitUnicodeString(&curName, L"\\??\\C:\\Users\\Public\\adreno750.log");
    InitializeObjectAttributes(&oa, &curName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&hOld,
                                 DELETE | SYNCHRONIZE,
                                 &oa, &iosb, NULL,
                                 FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 FILE_OPEN,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                                 NULL, 0))) {
        return;
    }
    RtlZeroMemory(buf, sizeof(buf));
    ri->ReplaceIfExists = TRUE;
    ri->RootDirectory = NULL;
    ri->FileNameLength = (ULONG)(sizeof(kPrevName) - sizeof(WCHAR));
    RtlCopyMemory(ri->FileName, kPrevName, ri->FileNameLength);
    (void)ZwSetInformationFile(hOld, &iosb, ri,
                               (ULONG)(FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + ri->FileNameLength),
                               FileRenameInformation);
    ZwClose(hOld);
}

static BOOLEAN LogOpenFileDeferred(VOID)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;

    if (g_File != NULL) {
        return TRUE;
    }
    if (!g_SyncPrimaryStarted) {
        LogRotatePrevious();
    }
    RtlInitUnicodeString(&name, L"\\??\\C:\\Users\\Public\\adreno750.log");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    /* Background LogWriterThread performs all ZwWriteFile calls off the GPU hot path,
     * so FILE_WRITE_THROUGH adds zero submit/DPC latency while ensuring logs survive hard resets.
     * If LogPrintSync already created the boot trace, open existing and append at EOF. */
    if (!NT_SUCCESS(ZwCreateFile(&g_File,
                                 FILE_GENERIC_WRITE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                 &oa, &iosb, NULL,
                                 FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 g_SyncPrimaryStarted ? FILE_OPEN_IF : FILE_OVERWRITE_IF,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH,
                                 NULL, 0))) {
        g_File = NULL;
        return FALSE;
    }
    g_SyncPrimaryStarted = TRUE;
    {
        FILE_STANDARD_INFORMATION fsi;
        if (NT_SUCCESS(ZwQueryInformationFile(g_File, &iosb, &fsi, sizeof(fsi), FileStandardInformation)) &&
            fsi.EndOfFile.QuadPart > 0) {
            g_LogBytes = (ULONGLONG)fsi.EndOfFile.QuadPart;
        }
    }
    return TRUE;
}

static KSTART_ROUTINE LogWriterThread;
static VOID LogWriterThread(PVOID Ctx)
{
    PUCHAR chunk;
    PVOID waits[2];
    LARGE_INTEGER timeout;
    LARGE_INTEGER startTime, lastFlush, lastOpenAttempt, freq;
    BOOLEAN dirty = FALSE;
    ULONG openAttempts = 0;

    UNREFERENCED_PARAMETER(Ctx);
    chunk = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, A740_LOG_CHUNK_BYTES, A740_POOL_TAG);
    if (chunk == NULL) {
        PsTerminateSystemThread(STATUS_NO_MEMORY);
        return;
    }

    waits[0] = &g_LogStopEvent;
    waits[1] = &g_LogWakeEvent;
    freq.QuadPart = 0;
    startTime = KeQueryPerformanceCounter(&freq);
    lastFlush = startTime;
    lastOpenAttempt.QuadPart = 0;

    for (;;) {
        LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
        BOOLEAN explicitFlush;

        if (g_File == NULL && openAttempts < 10u) {
            BOOLEAN bootReady = LogIsAutoChkComplete();
            BOOLEAN failsafe = (freq.QuadPart > 0 &&
                                (now.QuadPart - startTime.QuadPart) >= freq.QuadPart * 180LL);
            BOOLEAN retryDue = (openAttempts == 0u) ||
                               (freq.QuadPart > 0 &&
                                (now.QuadPart - lastOpenAttempt.QuadPart) >= freq.QuadPart * 2LL);
            if ((bootReady || failsafe) && retryDue) {
                lastOpenAttempt = now;
                openAttempts++;
                if (g_SyncLockInit) {
                    (void)KeWaitForSingleObject(&g_SyncFileLock, Executive, KernelMode, FALSE, NULL);
                }
                if (LogOpenFileDeferred()) {
                    lastFlush = now;
                }
                if (g_SyncLockInit) {
                    KeReleaseMutex(&g_SyncFileLock, FALSE);
                }
            }
        }

        explicitFlush = (InterlockedExchange(&g_LogFlushRequested, 0) != 0);
        if (g_File != NULL) {
            if (g_SyncLockInit) {
                (void)KeWaitForSingleObject(&g_SyncFileLock, Executive, KernelMode, FALSE, NULL);
            }
            if (g_File != NULL) {
                ULONG got;
                while ((got = LogRingDrainChunk(chunk, A740_LOG_CHUNK_BYTES)) > 0u) {
                    LogWriteFileBytes(chunk, got);
                    dirty = TRUE;
                }
                {
                    BOOLEAN periodicFlush = (dirty && freq.QuadPart > 0 &&
                                             (now.QuadPart - lastFlush.QuadPart) >= freq.QuadPart * 2LL);
                    if (explicitFlush || periodicFlush) {
                        IO_STATUS_BLOCK iosb;
                        (void)ZwFlushBuffersFile(g_File, &iosb);
                        lastFlush = now;
                        dirty = FALSE;
                    }
                }
            }
            if (g_SyncLockInit) {
                KeReleaseMutex(&g_SyncFileLock, FALSE);
            }
        }
        if (explicitFlush) {
            KeSetEvent(&g_LogFlushEvent, 0, FALSE);
        }

        if (KeReadStateEvent(&g_LogStopEvent) != 0) {
            break;
        }

        if (g_File == NULL && openAttempts < 10u) {
            /* Poll lightly while waiting for smss/autochk to finish and services.exe
             * to create SC_AutoStartComplete, keeping early logs buffered in g_RingBuf. */
            timeout.QuadPart = -2500000LL; /* 250 ms */
            (void)KeWaitForSingleObject(&g_LogStopEvent, Executive, KernelMode, FALSE, &timeout);
        } else {
            /* True 0 Hz idle wait when no buffered log writes need periodic flush */
            timeout.QuadPart = -20000000LL; /* 2000 ms flush deadline only while dirty */
            (void)KeWaitForMultipleObjects(2u, waits, WaitAny, Executive, KernelMode, FALSE,
                                           dirty ? &timeout : NULL, NULL);
        }
    }

    /* Final drain on driver unload (only if the file was already opened; never touch C:
     * if unloading during early boot before autochk completed). */
    if (g_SyncLockInit) {
        (void)KeWaitForSingleObject(&g_SyncFileLock, Executive, KernelMode, FALSE, NULL);
    }
    if (g_File != NULL) {
        for (;;) {
            ULONG got = LogRingDrainChunk(chunk, A740_LOG_CHUNK_BYTES);
            if (got == 0u) {
                break;
            }
            LogWriteFileBytes(chunk, got);
            dirty = TRUE;
        }
        if (dirty) {
            IO_STATUS_BLOCK iosb;
            (void)ZwFlushBuffersFile(g_File, &iosb);
        }
    }
    if (g_SyncLockInit) {
        KeReleaseMutex(&g_SyncFileLock, FALSE);
    }
    ExFreePoolWithTag(chunk, A740_POOL_TAG);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

VOID LogEarlyInit(VOID)
{
    if (!g_SyncLockInit) {
        KeInitializeMutex(&g_SyncFileLock, 0);
        KeMemoryBarrier();
        g_SyncLockInit = TRUE;
    }
}

VOID LogOpen(VOID)
{
    HANDLE th = NULL;

    LogEarlyInit();
    KeInitializeSpinLock(&g_RingLock);
    /* Do NOT reset g_SyncFileUsed: LogPrintSync may already have created the boot trace
     * before LogOpen() starts the async writer (preserve append mode). */
    KeInitializeEvent(&g_LogWakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&g_LogFlushEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&g_LogStopEvent, NotificationEvent, FALSE);
    g_File = NULL;
    g_LogBytes = 0;
    g_RingHead = 0;
    g_RingTail = 0;
    g_LogDropped = 0;
    g_LogFlushRequested = 0;

    /* Allocate the 256 KiB ring buffer now, but defer opening C:\Users\Public\adreno750.log
     * to LogWriterThread after autochk.exe completes so we never block FSCTL_LOCK_VOLUME. */
    g_RingBuf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, A740_LOG_RING_BYTES, A740_POOL_TAG);
    g_LogInit = TRUE;
    if (g_RingBuf != NULL) {
        if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, LogWriterThread, NULL))) {
            (void)ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_LogThread, NULL);
            ZwClose(th);
        }
    }
}

VOID LogFlush(VOID)
{
    LARGE_INTEGER timeout;
    if (!g_LogInit || g_LogThread == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeClearEvent(&g_LogFlushEvent);
    InterlockedExchange(&g_LogFlushRequested, 1);
    KeSetEvent(&g_LogWakeEvent, 0, FALSE);
    timeout.QuadPart = -5000000LL; /* 500 ms max */
    (void)KeWaitForSingleObject(&g_LogFlushEvent, Executive, KernelMode, FALSE, &timeout);
}

VOID LogClose(VOID)
{
    if (!g_LogInit) {
        return;
    }
    if (g_LogThread != NULL) {
        KeSetEvent(&g_LogStopEvent, 0, FALSE);
        KeSetEvent(&g_LogWakeEvent, 0, FALSE);
        (void)KeWaitForSingleObject(g_LogThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_LogThread);
        g_LogThread = NULL;
    }
    {
        KIRQL oldIrql;
        PUCHAR ring;
        KeAcquireSpinLock(&g_RingLock, &oldIrql);
        ring = g_RingBuf;
        g_RingBuf = NULL;
        g_LogInit = FALSE;
        KeReleaseSpinLock(&g_RingLock, oldIrql);
        if (ring != NULL) {
            ExFreePoolWithTag(ring, A740_POOL_TAG);
        }
    }
    if (g_SyncLockInit) {
        (void)KeWaitForSingleObject(&g_SyncFileLock, Executive, KernelMode, FALSE, NULL);
    }
    if (g_File != NULL) {
        ZwClose(g_File);
        g_File = NULL;
    }
    if (g_SyncLockInit) {
        KeReleaseMutex(&g_SyncFileLock, FALSE);
    }
}

VOID LogPrint(_In_z_ _Printf_format_string_ PCSTR Fmt, ...)
{
    va_list args;
    CHAR text[512];
    SIZE_T length = 0;
    NTSTATUS st;

    if (!g_LogInit || KeGetCurrentIrql() > DISPATCH_LEVEL) {
        return;
    }
    va_start(args, Fmt);
    st = RtlStringCbVPrintfA(text, sizeof(text), Fmt, args);
    va_end(args);
    if (!NT_SUCCESS(st) && st != STATUS_BUFFER_OVERFLOW) {
        return;
    }
    if (!NT_SUCCESS(RtlStringCbLengthA(text, sizeof(text), &length)) || length == 0) {
        return;
    }

    LogRingAppend(text, length);

    if (g_LogThread != NULL) {
        KeSetEvent(&g_LogWakeEvent, 0, FALSE);
    }
}

/* Append one complete line to C:\Users\Public\adreno750.log right now:
 * open (create/rotate once on first call) -> write at EOF -> flush -> close.
 * Never keeps a handle open, so autochk volume locking is unaffected. */
VOID LogPrintSync(_In_z_ _Printf_format_string_ PCSTR Fmt, ...)
{
    va_list args;
    CHAR text[512];
    SIZE_T length = 0;
    NTSTATUS st;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    BOOLEAN primaryOpened = FALSE;
    BOOLEAN ok = FALSE;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    va_start(args, Fmt);
    st = RtlStringCbVPrintfA(text, sizeof(text), Fmt, args);
    va_end(args);
    if (!NT_SUCCESS(st) && st != STATUS_BUFFER_OVERFLOW) {
        return;
    }
    if (!NT_SUCCESS(RtlStringCbLengthA(text, sizeof(text), &length)) || length == 0) {
        return;
    }

    if (!g_SyncLockInit) LogEarlyInit();
    if (!NT_SUCCESS(KeWaitForSingleObject(&g_SyncFileLock, Executive, KernelMode, FALSE, NULL))) {
        return;
    }

    /* Primary path first; once per load rotate old log and start fresh. Every
     * subsequent write opens the real file, queries true EOF under lock, appends
     * one complete line, and synchronously flushes before closing. Fallback only
     * covers early DriverEntry before the DOS C: symlink exists. */
    {
        static const WCHAR kPrimary[] = L"\\??\\C:\\Users\\Public\\adreno750.log";
        static const WCHAR kFallback[] = L"\\SystemRoot\\Temp\\adreno750.log";
        BOOLEAN firstPrimary = (!g_SyncPrimaryStarted);
        ULONG pi;

        for (pi = 0u; pi < 2u && h == NULL; pi++) {
            const WCHAR *path = (pi == 0u) ? kPrimary : kFallback;
            BOOLEAN overwrite = (pi == 0u && firstPrimary);
            if (overwrite) LogRotatePrevious();
            RtlInitUnicodeString(&name, path);
            InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
            if (NT_SUCCESS(ZwCreateFile(&h,
                                        FILE_GENERIC_WRITE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                        &oa, &iosb, NULL,
                                        FILE_ATTRIBUTE_NORMAL,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        overwrite ? FILE_OVERWRITE_IF : FILE_OPEN_IF,
                                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH,
                                        NULL, 0))) {
                primaryOpened = (pi == 0u);
            } else {
                h = NULL;
            }
        }
        if (h != NULL) {
            FILE_STANDARD_INFORMATION fsi;
            LARGE_INTEGER off;
            off.QuadPart = 0;
            if (NT_SUCCESS(ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation))) {
                off.QuadPart = fsi.EndOfFile.QuadPart;
            } else if (g_LogBytes > 0ULL) {
                off.QuadPart = (LONGLONG)g_LogBytes;
            }
            {
                NTSTATUS wst = ZwWriteFile(h, NULL, NULL, NULL, &iosb, text, (ULONG)length, &off, NULL);
                ULONG written = NT_SUCCESS(wst) ? (ULONG)iosb.Information : 0u;
                (void)ZwFlushBuffersFile(h, &iosb);
                if (written > 0u) {
                    InterlockedExchange(&g_SyncFileUsed, 1);
                    g_LogBytes = (ULONGLONG)off.QuadPart + (ULONGLONG)written;
                }
                ok = (written == (ULONG)length);
            }
            ZwClose(h);
        }
        if (primaryOpened) g_SyncPrimaryStarted = TRUE;
    }

    if (!ok) {
        /* Keep the line in the async ring only if every synchronous path failed. */
        LogRingAppend(text, length);
        if (g_LogThread != NULL) KeSetEvent(&g_LogWakeEvent, 0, FALSE);
    }
    KeReleaseMutex(&g_SyncFileLock, FALSE);
}
