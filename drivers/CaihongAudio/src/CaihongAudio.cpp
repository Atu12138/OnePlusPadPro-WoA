/*
 * CaihongAudio.cpp - Native Windows 11 ARM64 PortCls WaveRT + Topology Driver
 * for OnePlus Pad Pro (caihong / OPD2404, SM8650, 6x AW88261 + AudioReach TDM).
 */
#define PUT_GUIDS_HERE
#include <portcls.h>
#include "CaihongAudHw.h"

inline void *__cdecl operator new(size_t, void *p) noexcept { return p; }
void __cdecl operator delete(void *p) noexcept { if (p) ExFreePoolWithTag(p, CAIHONG_AUD_TAG); }
void __cdecl operator delete(void *p, size_t) noexcept { if (p) ExFreePoolWithTag(p, CAIHONG_AUD_TAG); }

template <typename TDerived, typename TInterface>
class DECLSPEC_NOVTABLE CCaihongUnknown : public TInterface {
protected:
    volatile LONG m_RefCount;
    CCaihongUnknown() : m_RefCount(1) {}
    ~CCaihongUnknown() {}

public:
    template <typename... TArgs>
    static TDerived *Create(TArgs &&...args) {
        void *mem = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(TDerived), CAIHONG_AUD_TAG);
        if (!mem) return NULL;
        return new (mem) TDerived(static_cast<TArgs &&>(args)...);
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return (ULONG)InterlockedIncrement(&m_RefCount);
    }

    STDMETHODIMP_(ULONG) Release() override {
        ULONG rc = (ULONG)InterlockedDecrement(&m_RefCount);
        if (rc == 0) {
            TDerived *self = static_cast<TDerived *>(this);
            self->~TDerived();
            ExFreePoolWithTag(self, CAIHONG_AUD_TAG);
        }
        return rc;
    }

    STDMETHODIMP_(NTSTATUS) QueryInterface(
        _In_ REFIID InterfaceId,
        _COM_Outptr_ PVOID *Interface
    ) override {
        if (!Interface) return STATUS_INVALID_PARAMETER;
        *Interface = NULL;
        if (IsEqualGUIDAligned(InterfaceId, IID_IUnknown) ||
            static_cast<TDerived *>(this)->MatchesIID(InterfaceId)) {
            *Interface = static_cast<TInterface *>(this);
            AddRef();
            return STATUS_SUCCESS;
        }
        return STATUS_INVALID_PARAMETER;
    }
};

static const GUID g_GuidCatAudio    = { STATIC_KSCATEGORY_AUDIO };
static const GUID g_GuidNodeDac     = { STATIC_KSNODETYPE_DAC };
static const GUID g_GuidNodeAdc     = { STATIC_KSNODETYPE_ADC };
static const GUID g_GuidNodeVolume  = { STATIC_KSNODETYPE_VOLUME };
static const GUID g_GuidNodeMute    = { STATIC_KSNODETYPE_MUTE };
static const GUID g_GuidNodeSpeaker = { STATIC_KSNODETYPE_SPEAKER };
static const GUID g_GuidNodeMicArr  = { STATIC_KSNODETYPE_MICROPHONE_ARRAY };
static const GUID g_GuidPropAudio   = { STATIC_KSPROPSETID_Audio };
static const GUID g_GuidPropJack    = { STATIC_KSPROPSETID_Jack };
static const GUID g_GuidPropTypeGen = { STATIC_KSPROPTYPESETID_General };
static const GUID g_GuidSubPcm      = { STATIC_KSDATAFORMAT_SUBTYPE_PCM };
static const GUID g_GuidFmtAudio    = { STATIC_KSDATAFORMAT_TYPE_AUDIO };
static const GUID g_GuidSpecWfx     = { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX };
static const GUID g_GuidWildcard    = { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } };

static CAIHONG_AUD_HW   *g_Hw           = NULL;
static PDRIVER_DISPATCH  g_PcPnpDispatch = NULL;
static PDRIVER_UNLOAD    g_PcUnload      = NULL;

/* ============================================================================
 * WaveRT Render Stream
 * ========================================================================== */
class CCaihongWaveRTStream : public CCaihongUnknown<CCaihongWaveRTStream, IMiniportWaveRTStreamNotification> {
private:
    CAIHONG_AUD_HW    *m_Hw;
    PPORTWAVERTSTREAM  m_PortStream;
    PMDL               m_BufferMdl;
    PVOID              m_BufferVa;
    ULONG              m_BufferSize;
    ULONG              m_FifoBytes;
    KSSTATE            m_State;

public:
    CCaihongWaveRTStream(CAIHONG_AUD_HW *hw, PPORTWAVERTSTREAM portStream)
        : m_Hw(hw), m_PortStream(portStream), m_BufferMdl(NULL), m_BufferVa(NULL),
          m_BufferSize(0), m_FifoBytes(CAIHONG_AUD_HW_FIFO_BYTES), m_State(KSSTATE_STOP) {
        if (m_PortStream) m_PortStream->AddRef();
    }

    ~CCaihongWaveRTStream() {
        CleanupBuffer();
        if (m_PortStream) {
            m_PortStream->Release();
            m_PortStream = NULL;
        }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStream) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStreamNotification);
    }

    VOID CleanupBuffer() {
        if (m_Hw) CaihongAudHwDetachRing(m_Hw);
        if (m_BufferVa && m_BufferMdl && m_PortStream) {
            m_PortStream->UnmapAllocatedPages(m_BufferVa, m_BufferMdl);
            m_BufferVa = NULL;
        }
        if (m_BufferMdl && m_PortStream) {
            m_PortStream->FreePagesFromMdl(m_BufferMdl);
            m_BufferMdl = NULL;
        }
        m_BufferSize = 0;
    }

    NTSTATUS AllocateRingCommon(
        ULONG                NotificationCount,
        ULONG                RequestedSize,
        PMDL                *AudioBufferMdl,
        ULONG               *ActualSize,
        ULONG               *OffsetFromFirstPage,
        MEMORY_CACHING_TYPE *CacheType
    ) {
        if (!AudioBufferMdl || !ActualSize || !OffsetFromFirstPage || !CacheType || !m_PortStream || !m_Hw)
            return STATUS_INVALID_PARAMETER;
        *AudioBufferMdl = NULL;
        *ActualSize = 0;
        *OffsetFromFirstPage = 0;
        *CacheType = MmCached;

        CleanupBuffer();

        ULONG nCount = (NotificationCount >= 1U) ? NotificationCount : 2U;
        if (nCount > 8U) nCount = 8U;

        ULONG gran = nCount * CAIHONG_AUD_5MS_BYTES;
        ULONG sz = RequestedSize;
        if (sz < 2U * CAIHONG_AUD_5MS_BYTES) sz = 2U * CAIHONG_AUD_5MS_BYTES;
        sz = ((sz + gran - 1U) / gran) * gran;
        if (sz > 32U * CAIHONG_AUD_10MS_BYTES) sz = (32U * CAIHONG_AUD_10MS_BYTES / gran) * gran;
        if (sz < gran) sz = gran;

        ULONG allocSz = (sz + 0xFFFU) & ~0xFFFU;
        PHYSICAL_ADDRESS lo = { .QuadPart = 0 };
        PHYSICAL_ADDRESS hi = { .QuadPart = 0xFFFFFFFFULL };
        PMDL mdl = m_PortStream->AllocateContiguousPagesForMdl(lo, hi, allocSz);
        if (!mdl) {
            CaihongAudLogKv("[RT] AllocContig fail", allocSz, nCount, RequestedSize, 0);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        PVOID va = m_PortStream->MapAllocatedPages(mdl, MmNonCached);
        if (!va) {
            CaihongAudLog("[RT] MapAllocatedPages fail\r\n");
            m_PortStream->FreePagesFromMdl(mdl);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlZeroMemory(va, allocSz);

        m_BufferMdl  = mdl;
        m_BufferVa   = va;
        m_BufferSize = sz;

        NTSTATUS st = CaihongAudHwAttachRing(m_Hw, va, sz, nCount, &m_FifoBytes);
        if (!NT_SUCCESS(st)) {
            CleanupBuffer();
            return st;
        }

        *AudioBufferMdl      = mdl;
        *ActualSize          = sz;
        *OffsetFromFirstPage = 0U;
        *CacheType           = MmNonCached;
        return STATUS_SUCCESS;
    }

    IMP_IMiniportWaveRTStream;
    IMP_IMiniportWaveRTStreamNotification;
};

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::SetFormat(_In_ PKSDATAFORMAT DataFormat) {
    if (!DataFormat || DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX))
        return STATUS_INVALID_PARAMETER;
    const WAVEFORMATEX *wfx = &((const KSDATAFORMAT_WAVEFORMATEX *)DataFormat)->WaveFormatEx;
    if (wfx->nChannels != CAIHONG_AUD_CHANNELS ||
        wfx->nSamplesPerSec != CAIHONG_AUD_RATE ||
        wfx->wBitsPerSample != CAIHONG_AUD_BITS)
        return STATUS_NO_MATCH;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::SetState(_In_ KSSTATE State) {
    CaihongAudLogKv("[RT] SetState", (ULONG)m_State, (ULONG)State, 0, 0);
    NTSTATUS st = STATUS_SUCCESS;
    if (State == KSSTATE_RUN) {
        if (m_State != KSSTATE_RUN) st = CaihongAudHwStartStream(m_Hw);
    } else if (State == KSSTATE_PAUSE) {
        if (m_State == KSSTATE_RUN) CaihongAudHwStopStream(m_Hw, FALSE);
    } else if (State == KSSTATE_STOP || State == KSSTATE_ACQUIRE) {
        CaihongAudHwStopStream(m_Hw, (State == KSSTATE_STOP) ? TRUE : FALSE);
    }
    if (NT_SUCCESS(st)) m_State = State;
    return st;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::GetPosition(_Out_ PKSAUDIO_POSITION Position) {
    if (!Position || !m_Hw) return STATUS_INVALID_PARAMETER;
    CaihongAudHwGetPosition(m_Hw, &Position->PlayOffset, &Position->WriteOffset);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::AllocateAudioBuffer(
    _In_ ULONG RequestedSize, _Out_ PMDL *AudioBufferMdl, _Out_ ULONG *ActualSize,
    _Out_ ULONG *OffsetFromFirstPage, _Out_ MEMORY_CACHING_TYPE *CacheType
) {
    return AllocateRingCommon(2U, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CCaihongWaveRTStream::FreeAudioBuffer(_In_opt_ PMDL AudioBufferMdl, _In_ ULONG BufferSize) {
    UNREFERENCED_PARAMETER(AudioBufferMdl);
    UNREFERENCED_PARAMETER(BufferSize);
    CleanupBuffer();
}

STDMETHODIMP_(VOID) CCaihongWaveRTStream::GetHWLatency(_Out_ KSRTAUDIO_HWLATENCY *hwLatency) {
    if (!hwLatency) return;
    hwLatency->FifoSize     = m_FifoBytes;
    hwLatency->ChipsetDelay = 0U;
    hwLatency->CodecDelay   = 0U;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::GetPositionRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::GetClockRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::AllocateBufferWithNotification(
    _In_ ULONG NotificationCount, _In_ ULONG RequestedSize, _Out_ PMDL *AudioBufferMdl,
    _Out_ ULONG *ActualSize, _Out_ ULONG *OffsetFromFirstPage, _Out_ MEMORY_CACHING_TYPE *CacheType
) {
    return AllocateRingCommon(NotificationCount, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CCaihongWaveRTStream::FreeBufferWithNotification(_In_ PMDL AudioBufferMdl, _In_ ULONG BufferSize) {
    UNREFERENCED_PARAMETER(AudioBufferMdl);
    UNREFERENCED_PARAMETER(BufferSize);
    CleanupBuffer();
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::RegisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
    return CaihongAudHwRegisterEvent(m_Hw, NotificationEvent);
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTStream::UnregisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
    return CaihongAudHwUnregisterEvent(m_Hw, NotificationEvent);
}

/* ============================================================================
 * WaveRT Miniport
 * ========================================================================== */
static KSDATARANGE_AUDIO g_WavePinDataRangePcm = {
    {
        sizeof(KSDATARANGE_AUDIO), 0, 0, 0,
        { STATIC_KSDATAFORMAT_TYPE_AUDIO },
        { STATIC_KSDATAFORMAT_SUBTYPE_PCM },
        { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX }
    },
    CAIHONG_AUD_CHANNELS,
    CAIHONG_AUD_BITS,
    CAIHONG_AUD_BITS,
    CAIHONG_AUD_RATE,
    CAIHONG_AUD_RATE
};
static PKSDATARANGE g_WaveHostPinRanges[] = { (PKSDATARANGE)&g_WavePinDataRangePcm };

static KSDATARANGE g_AnalogBridgeRange = {
    sizeof(KSDATARANGE), 0, 0, 0,
    { STATIC_KSDATAFORMAT_TYPE_AUDIO },
    { STATIC_KSDATAFORMAT_SUBTYPE_ANALOG },
    { STATIC_KSDATAFORMAT_SPECIFIER_NONE }
};
static PKSDATARANGE g_AnalogBridgeRanges[] = { &g_AnalogBridgeRange };

static const PCPIN_DESCRIPTOR g_WavePins[] = {
    {
        1, 1, 0, NULL,
        { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_WaveHostPinRanges), g_WaveHostPinRanges,
          KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_SINK, &g_GuidCatAudio, NULL, 0 }
    },
    {
        0, 0, 0, NULL,
        { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
          KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &g_GuidCatAudio, NULL, 0 }
    }
};
static const PCNODE_DESCRIPTOR g_WaveNodes[] = { { 0, NULL, &g_GuidNodeDac, NULL } };
static const PCCONNECTION_DESCRIPTOR g_WaveConnections[] = {
    { PCFILTER_NODE, 0, 0, KSNODEPIN_STANDARD_IN },
    { 0, KSNODEPIN_STANDARD_OUT, PCFILTER_NODE, 1 }
};
static const GUID g_WaveCategories[] = {
    { STATIC_KSCATEGORY_AUDIO },
    { STATIC_KSCATEGORY_RENDER },
    { STATIC_KSCATEGORY_REALTIME }
};
static PCFILTER_DESCRIPTOR g_WaveFilterDesc = {
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(g_WavePins), g_WavePins,
    sizeof(PCNODE_DESCRIPTOR), RTL_NUMBER_OF(g_WaveNodes), g_WaveNodes,
    RTL_NUMBER_OF(g_WaveConnections), g_WaveConnections,
    RTL_NUMBER_OF(g_WaveCategories), g_WaveCategories
};

class CCaihongWaveRTMiniport : public CCaihongUnknown<CCaihongWaveRTMiniport, IMiniportWaveRT> {
private:
    CAIHONG_AUD_HW *m_Hw;
    PPORTWAVERT     m_Port;
public:
    explicit CCaihongWaveRTMiniport(CAIHONG_AUD_HW *hw) : m_Hw(hw), m_Port(NULL) {}
    ~CCaihongWaveRTMiniport() { if (m_Port) { m_Port->Release(); m_Port = NULL; } }
    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) || IsEqualGUIDAligned(iid, IID_IMiniportWaveRT);
    }
    IMP_IMiniportWaveRT;
};

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTMiniport::Init(_In_ PUNKNOWN UnknownAdapter, _In_ PRESOURCELIST ResourceList, _In_ PPORTWAVERT Port) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTMiniport::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_WaveFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTMiniport::DataRangeIntersection(
    _In_ ULONG PinId, _In_ PKSDATARANGE DataRange, _In_ PKSDATARANGE MatchingDataRange,
    _In_ ULONG OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(MatchingDataRange);
    if (!DataRange || !ResultantFormatLength || PinId != 0U) return STATUS_NOT_IMPLEMENTED;
    if ((!IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidFmtAudio) &&
         !IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidWildcard)) ||
        (!IsEqualGUIDAligned(DataRange->SubFormat, g_GuidSubPcm) &&
         !IsEqualGUIDAligned(DataRange->SubFormat, g_GuidWildcard)) ||
        DataRange->FormatSize < sizeof(KSDATARANGE_AUDIO))
        return STATUS_NO_MATCH;

    const KSDATARANGE_AUDIO *ar = (const KSDATARANGE_AUDIO *)DataRange;
    if (ar->MaximumChannels < CAIHONG_AUD_CHANNELS ||
        ar->MinimumBitsPerSample > CAIHONG_AUD_BITS || ar->MaximumBitsPerSample < CAIHONG_AUD_BITS ||
        ar->MinimumSampleFrequency > CAIHONG_AUD_RATE || ar->MaximumSampleFrequency < CAIHONG_AUD_RATE)
        return STATUS_NO_MATCH;

    const ULONG needSize = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
    *ResultantFormatLength = needSize;
    if (OutputBufferLength == 0U) return STATUS_BUFFER_OVERFLOW;
    if (OutputBufferLength < needSize || !ResultantFormat) return STATUS_BUFFER_TOO_SMALL;

    KSDATAFORMAT_WAVEFORMATEXTENSIBLE *out = (KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)ResultantFormat;
    RtlZeroMemory(out, needSize);
    out->DataFormat.FormatSize                     = needSize;
    out->DataFormat.MajorFormat                    = g_GuidFmtAudio;
    out->DataFormat.SubFormat                      = g_GuidSubPcm;
    out->DataFormat.Specifier                      = g_GuidSpecWfx;
    out->DataFormat.SampleSize                     = CAIHONG_AUD_BLOCK_ALIGN;
    out->WaveFormatExt.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
    out->WaveFormatExt.Format.nChannels            = CAIHONG_AUD_CHANNELS;
    out->WaveFormatExt.Format.nSamplesPerSec       = CAIHONG_AUD_RATE;
    out->WaveFormatExt.Format.wBitsPerSample       = CAIHONG_AUD_BITS;
    out->WaveFormatExt.Format.nBlockAlign          = CAIHONG_AUD_BLOCK_ALIGN;
    out->WaveFormatExt.Format.nAvgBytesPerSec      = CAIHONG_AUD_AVG_BPS;
    out->WaveFormatExt.Format.cbSize               = 22U;
    out->WaveFormatExt.Samples.wValidBitsPerSample = CAIHONG_AUD_BITS;
    out->WaveFormatExt.dwChannelMask               = KSAUDIO_SPEAKER_STEREO;
    out->WaveFormatExt.SubFormat                   = g_GuidSubPcm;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTMiniport::GetDeviceDescription(_Out_ PDEVICE_DESCRIPTION DeviceDescription) {
    UNREFERENCED_PARAMETER(DeviceDescription);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CCaihongWaveRTMiniport::NewStream(
    _Out_ PMINIPORTWAVERTSTREAM *Stream, _In_ PPORTWAVERTSTREAM PortStream,
    _In_ ULONG Pin, _In_ BOOLEAN Capture, _In_ PKSDATAFORMAT DataFormat
) {
    if (!Stream || !PortStream || Pin != 0U || Capture) return STATUS_INVALID_PARAMETER;
    *Stream = NULL;
    CCaihongWaveRTStream *s = CCaihongWaveRTStream::Create(m_Hw, PortStream);
    if (!s) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS st = s->SetFormat(DataFormat);
    if (!NT_SUCCESS(st)) { s->Release(); return st; }
    *Stream = s;
    return STATUS_SUCCESS;
}

/* ============================================================================
 * Topology Miniport (Volume + Mute + Internal Speaker Jack)
 * ========================================================================== */
static NTSTATUS TopoPropCpuResources(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSAUDIO_CPU_RESOURCES_NOT_HOST_CPU;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_TOO_SMALL;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS TopoPropVolume(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        const ULONG fullSize = sizeof(KSPROPERTY_DESCRIPTION) + sizeof(KSPROPERTY_MEMBERSHEADER) +
                               (CAIHONG_AUD_CHANNELS * sizeof(KSPROPERTY_STEPPING_LONG));
        if (Req->ValueSize == 0U) { Req->ValueSize = fullSize; return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags       = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize   = fullSize;
            desc->PropTypeSet.Set   = g_GuidPropTypeGen;
            desc->PropTypeSet.Id    = VT_I4;
            desc->PropTypeSet.Flags = 0U;
            desc->MembersListCount  = 1U;
            desc->Reserved          = 0U;
            if (Req->ValueSize >= fullSize) {
                PKSPROPERTY_MEMBERSHEADER mh = (PKSPROPERTY_MEMBERSHEADER)(desc + 1);
                mh->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
                mh->MembersSize  = sizeof(KSPROPERTY_STEPPING_LONG);
                mh->MembersCount = CAIHONG_AUD_CHANNELS;
                mh->Flags        = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL;
                PKSPROPERTY_STEPPING_LONG rng = (PKSPROPERTY_STEPPING_LONG)(mh + 1);
                for (ULONG i = 0U; i < CAIHONG_AUD_CHANNELS; i++) {
                    rng[i].SteppingDelta        = (ULONG)CAIHONG_VOL_STEP_DB_FIXED;
                    rng[i].Reserved             = 0U;
                    rng[i].Bounds.SignedMinimum = CAIHONG_VOL_MIN_DB_FIXED;
                    rng[i].Bounds.SignedMaximum = CAIHONG_VOL_MAX_DB_FIXED;
                }
                Req->ValueSize = fullSize;
            } else {
                Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            }
            return STATUS_SUCCESS;
        }
        Req->ValueSize = fullSize;
        return STATUS_BUFFER_TOO_SMALL;
    }

    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    /* v1.2.5.0: 0/1 为左右声道；-1 或任意主通道哨兵值统一归并为主通道，绝不因通道值拒绝 Windows 音量 SET */
    if (ch != 0 && ch != 1) ch = -1;
    if (Req->ValueSize < sizeof(LONG) || !Req->Value) { Req->ValueSize = sizeof(LONG); return STATUS_BUFFER_TOO_SMALL; }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PLONG)Req->Value = CaihongAudHwGetVolume(g_Hw, ch);
        Req->ValueSize = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        CaihongAudHwSetVolume(g_Hw, ch, *(PLONG)Req->Value);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS TopoPropMute(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize == 0U) { Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION); return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags       = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize   = sizeof(KSPROPERTY_DESCRIPTION);
            desc->PropTypeSet.Set   = g_GuidPropTypeGen;
            desc->PropTypeSet.Id    = VT_BOOL;
            desc->PropTypeSet.Flags = 0U;
            desc->MembersListCount  = 0U;
            desc->Reserved          = 0U;
            Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_BUFFER_TOO_SMALL;
    }

    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch != 0 && ch != 1) ch = -1;
    if (Req->ValueSize < sizeof(BOOL) || !Req->Value) { Req->ValueSize = sizeof(BOOL); return STATUS_BUFFER_TOO_SMALL; }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PBOOL)Req->Value = CaihongAudHwGetMute(g_Hw, ch) ? TRUE : FALSE;
        Req->ValueSize = sizeof(BOOL);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        CaihongAudHwSetMute(g_Hw, ch, (*(PBOOL)Req->Value != 0) ? TRUE : FALSE);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS TopoPropJackDescription(_In_ PPCPROPERTY_REQUEST Req) {
    ULONG pinId = (Req->InstanceSize >= sizeof(ULONG) && Req->Instance) ? *(PULONG)Req->Instance : (ULONG)-1;
    if (pinId != 1U) return STATUS_INVALID_PARAMETER;
    const ULONG needSize = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize == 0U) { Req->ValueSize = needSize; return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize < needSize || !Req->Value) { Req->ValueSize = needSize; return STATUS_BUFFER_TOO_SMALL; }
        PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)Req->Value;
        mi->Size  = needSize;
        mi->Count = 1U;
        PKSJACK_DESCRIPTION jd = (PKSJACK_DESCRIPTION)(mi + 1);
        jd->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
        jd->Color          = 0U;
        jd->ConnectionType = eConnTypeUnknown;
        jd->GeoLocation    = eGeoLocBottom;
        jd->GenLocation    = eGenLocInternal;
        jd->PortConnection = ePortConnIntegratedDevice;
        jd->IsConnected    = TRUE;
        Req->ValueSize     = needSize;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static const PCPROPERTY_ITEM g_TopoVolProps[] = {
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_VOLUMELEVEL,
      PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropVolume },
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_CPU_RESOURCES,
      PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropCpuResources }
};
static const PCAUTOMATION_TABLE g_TopoVolAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_TopoVolProps), g_TopoVolProps, 0, 0, NULL, 0, 0, NULL, 0
};

static const PCPROPERTY_ITEM g_TopoMuteProps[] = {
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_MUTE,
      PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropMute },
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_CPU_RESOURCES,
      PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropCpuResources }
};
static const PCAUTOMATION_TABLE g_TopoMuteAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_TopoMuteProps), g_TopoMuteProps, 0, 0, NULL, 0, 0, NULL, 0
};

static const PCPROPERTY_ITEM g_TopoFilterProps[] = {
    { &g_GuidPropJack, KSPROPERTY_JACK_DESCRIPTION,
      PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropJackDescription }
};
static const PCAUTOMATION_TABLE g_TopoFilterAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_TopoFilterProps), g_TopoFilterProps, 0, 0, NULL, 0, 0, NULL, 0
};

static const PCPIN_DESCRIPTOR g_TopoPins[] = {
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
      KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &g_GuidCatAudio, NULL, 0 } },
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
      KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &g_GuidNodeSpeaker, NULL, 0 } }
};
static const PCNODE_DESCRIPTOR g_TopoNodes[] = {
    { 0, &g_TopoVolAuto,  &g_GuidNodeVolume, NULL },
    { 0, &g_TopoMuteAuto, &g_GuidNodeMute,   NULL }
};
static const PCCONNECTION_DESCRIPTOR g_TopoConnections[] = {
    { PCFILTER_NODE, 0, 0, KSNODEPIN_STANDARD_IN },
    { 0, KSNODEPIN_STANDARD_OUT, 1, KSNODEPIN_STANDARD_IN },
    { 1, KSNODEPIN_STANDARD_OUT, PCFILTER_NODE, 1 }
};
static const GUID g_TopoCategories[] = {
    { STATIC_KSCATEGORY_AUDIO },
    { STATIC_KSCATEGORY_TOPOLOGY }
};
static PCFILTER_DESCRIPTOR g_TopoFilterDesc = {
    0, &g_TopoFilterAuto,
    sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(g_TopoPins), g_TopoPins,
    sizeof(PCNODE_DESCRIPTOR), RTL_NUMBER_OF(g_TopoNodes), g_TopoNodes,
    RTL_NUMBER_OF(g_TopoConnections), g_TopoConnections,
    RTL_NUMBER_OF(g_TopoCategories), g_TopoCategories
};

class CCaihongTopologyMiniport : public CCaihongUnknown<CCaihongTopologyMiniport, IMiniportTopology> {
private:
    PPORTTOPOLOGY m_Port;
public:
    CCaihongTopologyMiniport() : m_Port(NULL) {}
    ~CCaihongTopologyMiniport() { if (m_Port) { m_Port->Release(); m_Port = NULL; } }
    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) || IsEqualGUIDAligned(iid, IID_IMiniportTopology);
    }
    IMP_IMiniportTopology;
};

STDMETHODIMP_(NTSTATUS) CCaihongTopologyMiniport::Init(_In_ PUNKNOWN UnknownAdapter, _In_ PRESOURCELIST ResourceList, _In_ PPORTTOPOLOGY Port) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CCaihongTopologyMiniport::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_TopoFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CCaihongTopologyMiniport::DataRangeIntersection(
    _In_ ULONG PinId, _In_ PKSDATARANGE DataRange, _In_ PKSDATARANGE MatchingDataRange,
    _In_ ULONG OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(PinId); UNREFERENCED_PARAMETER(DataRange); UNREFERENCED_PARAMETER(MatchingDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength); UNREFERENCED_PARAMETER(ResultantFormat); UNREFERENCED_PARAMETER(ResultantFormatLength);
    return STATUS_NOT_IMPLEMENTED;
}

/* ============================================================================
 * Built-in Dual-Mic Stereo Array WaveRT Capture + Topology ("WaveMic"/"TopoMic")
 * ========================================================================== */
class CCaihongMicWaveRTStream : public CCaihongUnknown<CCaihongMicWaveRTStream, IMiniportWaveRTStreamNotification> {
private:
    CAIHONG_AUD_HW    *m_Hw;
    PPORTWAVERTSTREAM  m_PortStream;
    PMDL               m_BufferMdl;
    PVOID              m_BufferVa;
    ULONG              m_BufferSize;
    ULONG              m_FifoBytes;
    KSSTATE            m_State;

public:
    CCaihongMicWaveRTStream(CAIHONG_AUD_HW *hw, PPORTWAVERTSTREAM portStream)
        : m_Hw(hw), m_PortStream(portStream), m_BufferMdl(NULL), m_BufferVa(NULL),
          m_BufferSize(0), m_FifoBytes(CAIHONG_AUD_HW_FIFO_BYTES), m_State(KSSTATE_STOP) {
        if (m_PortStream) m_PortStream->AddRef();
    }
    ~CCaihongMicWaveRTStream() {
        CleanupBuffer();
        if (m_PortStream) { m_PortStream->Release(); m_PortStream = NULL; }
    }
    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStream) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStreamNotification);
    }
    VOID CleanupBuffer() {
        if (m_Hw) CaihongAudHwCapDetachRing(m_Hw);
        if (m_BufferVa && m_BufferMdl && m_PortStream) {
            m_PortStream->UnmapAllocatedPages(m_BufferVa, m_BufferMdl);
            m_BufferVa = NULL;
        }
        if (m_BufferMdl && m_PortStream) {
            m_PortStream->FreePagesFromMdl(m_BufferMdl);
            m_BufferMdl = NULL;
        }
        m_BufferSize = 0;
    }
    NTSTATUS AllocateRingCommon(
        ULONG NotificationCount, ULONG RequestedSize, PMDL *AudioBufferMdl,
        ULONG *ActualSize, ULONG *OffsetFromFirstPage, MEMORY_CACHING_TYPE *CacheType
    ) {
        if (!AudioBufferMdl || !ActualSize || !OffsetFromFirstPage || !CacheType || !m_PortStream || !m_Hw)
            return STATUS_INVALID_PARAMETER;
        CleanupBuffer();
        ULONG nCount = (NotificationCount >= 1U) ? NotificationCount : 2U;
        if (nCount > 8U) nCount = 8U;
        ULONG gran = nCount * CAIHONG_AUD_10MS_BYTES;
        ULONG sz = RequestedSize;
        if (sz < 2U * CAIHONG_AUD_10MS_BYTES) sz = 2U * CAIHONG_AUD_10MS_BYTES;
        sz = ((sz + gran - 1U) / gran) * gran;
        if (sz > 32U * CAIHONG_AUD_10MS_BYTES) sz = (32U * CAIHONG_AUD_10MS_BYTES / gran) * gran;
        if (sz < gran) sz = gran;
        ULONG allocSz = (sz + 0xFFFU) & ~0xFFFU;
        PHYSICAL_ADDRESS lo = { .QuadPart = 0 }, hi = { .QuadPart = 0xFFFFFFFFULL };
        PMDL mdl = m_PortStream->AllocateContiguousPagesForMdl(lo, hi, allocSz);
        if (!mdl) return STATUS_INSUFFICIENT_RESOURCES;
        PVOID va = m_PortStream->MapAllocatedPages(mdl, MmNonCached);
        if (!va) { m_PortStream->FreePagesFromMdl(mdl); return STATUS_INSUFFICIENT_RESOURCES; }
        RtlZeroMemory(va, allocSz);
        m_BufferMdl = mdl; m_BufferVa = va; m_BufferSize = sz;
        NTSTATUS st = CaihongAudHwCapAttachRing(m_Hw, va, sz, nCount, &m_FifoBytes);
        if (!NT_SUCCESS(st)) { CleanupBuffer(); return st; }
        *AudioBufferMdl = mdl; *ActualSize = sz; *OffsetFromFirstPage = 0U; *CacheType = MmNonCached;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) SetFormat(_In_ PKSDATAFORMAT DataFormat) override {
        if (!DataFormat || DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX)) return STATUS_INVALID_PARAMETER;
        const WAVEFORMATEX *wfx = &((const KSDATAFORMAT_WAVEFORMATEX *)DataFormat)->WaveFormatEx;
        if (wfx->nChannels != CAIHONG_AUD_CHANNELS || wfx->nSamplesPerSec != CAIHONG_AUD_RATE || wfx->wBitsPerSample != CAIHONG_AUD_BITS)
            return STATUS_NO_MATCH;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) SetState(_In_ KSSTATE State) override {
        CaihongAudLogKv("[MIC-RT] SetState", (ULONG)m_State, (ULONG)State, 0, 0);
        NTSTATUS st = STATUS_SUCCESS;
        if (State == KSSTATE_RUN) {
            if (m_State != KSSTATE_RUN) st = CaihongAudHwCapStartStream(m_Hw);
        } else if (State == KSSTATE_PAUSE) {
            if (m_State == KSSTATE_RUN) CaihongAudHwCapStopStream(m_Hw, FALSE);
        } else if (State == KSSTATE_STOP || State == KSSTATE_ACQUIRE) {
            CaihongAudHwCapStopStream(m_Hw, (State == KSSTATE_STOP) ? TRUE : FALSE);
        }
        if (NT_SUCCESS(st)) m_State = State;
        return st;
    }
    STDMETHODIMP_(NTSTATUS) GetPosition(_Out_ PKSAUDIO_POSITION Position) override {
        if (!Position || !m_Hw) return STATUS_INVALID_PARAMETER;
        ULONGLONG w = 0, r = 0;
        CaihongAudHwCapGetPosition(m_Hw, &w, &r);
        Position->PlayOffset  = r;
        Position->WriteOffset = w;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) AllocateAudioBuffer(_In_ ULONG RequestedSize, _Out_ PMDL *AudioBufferMdl, _Out_ ULONG *ActualSize, _Out_ ULONG *OffsetFromFirstPage, _Out_ MEMORY_CACHING_TYPE *CacheType) override {
        return AllocateRingCommon(2U, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
    }
    STDMETHODIMP_(VOID) FreeAudioBuffer(_In_opt_ PMDL AudioBufferMdl, _In_ ULONG BufferSize) override {
        UNREFERENCED_PARAMETER(AudioBufferMdl); UNREFERENCED_PARAMETER(BufferSize); CleanupBuffer();
    }
    STDMETHODIMP_(VOID) GetHWLatency(_Out_ KSRTAUDIO_HWLATENCY *hwLatency) override {
        if (!hwLatency) return;
        hwLatency->FifoSize = m_FifoBytes; hwLatency->ChipsetDelay = 0; hwLatency->CodecDelay = 0;
    }
    STDMETHODIMP_(NTSTATUS) GetPositionRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) override { UNREFERENCED_PARAMETER(Register); return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP_(NTSTATUS) GetClockRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) override { UNREFERENCED_PARAMETER(Register); return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP_(NTSTATUS) AllocateBufferWithNotification(_In_ ULONG NotificationCount, _In_ ULONG RequestedSize, _Out_ PMDL *AudioBufferMdl, _Out_ ULONG *ActualSize, _Out_ ULONG *OffsetFromFirstPage, _Out_ MEMORY_CACHING_TYPE *CacheType) override {
        return AllocateRingCommon(NotificationCount, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
    }
    STDMETHODIMP_(VOID) FreeBufferWithNotification(_In_ PMDL AudioBufferMdl, _In_ ULONG BufferSize) override {
        UNREFERENCED_PARAMETER(AudioBufferMdl); UNREFERENCED_PARAMETER(BufferSize); CleanupBuffer();
    }
    STDMETHODIMP_(NTSTATUS) RegisterNotificationEvent(_In_ PKEVENT NotificationEvent) override { return CaihongAudHwCapRegisterEvent(m_Hw, NotificationEvent); }
    STDMETHODIMP_(NTSTATUS) UnregisterNotificationEvent(_In_ PKEVENT NotificationEvent) override { return CaihongAudHwCapUnregisterEvent(m_Hw, NotificationEvent); }
};

static const PCPIN_DESCRIPTOR g_MicWavePins[] = {
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
      KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &g_GuidCatAudio, NULL, 0 } },
    { 1, 1, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_WaveHostPinRanges), g_WaveHostPinRanges,
      KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_SINK, &g_GuidCatAudio, NULL, 0 } }
};
static const PCNODE_DESCRIPTOR g_MicWaveNodes[] = { { 0, NULL, &g_GuidNodeAdc, NULL } };
static const PCCONNECTION_DESCRIPTOR g_MicWaveConnections[] = {
    { PCFILTER_NODE, 0, 0, KSNODEPIN_STANDARD_IN },
    { 0, KSNODEPIN_STANDARD_OUT, PCFILTER_NODE, 1 }
};
static const GUID g_MicWaveCategories[] = {
    { STATIC_KSCATEGORY_AUDIO }, { STATIC_KSCATEGORY_CAPTURE }, { STATIC_KSCATEGORY_REALTIME }
};
static PCFILTER_DESCRIPTOR g_MicWaveFilterDesc = {
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(g_MicWavePins), g_MicWavePins,
    sizeof(PCNODE_DESCRIPTOR), RTL_NUMBER_OF(g_MicWaveNodes), g_MicWaveNodes,
    RTL_NUMBER_OF(g_MicWaveConnections), g_MicWaveConnections,
    RTL_NUMBER_OF(g_MicWaveCategories), g_MicWaveCategories
};

class CCaihongMicWaveRTMiniport : public CCaihongUnknown<CCaihongMicWaveRTMiniport, IMiniportWaveRT> {
private:
    CAIHONG_AUD_HW *m_Hw;
    PPORTWAVERT     m_Port;
public:
    explicit CCaihongMicWaveRTMiniport(CAIHONG_AUD_HW *hw) : m_Hw(hw), m_Port(NULL) {}
    ~CCaihongMicWaveRTMiniport() { if (m_Port) { m_Port->Release(); m_Port = NULL; } }
    bool MatchesIID(REFIID iid) const { return IsEqualGUIDAligned(iid, IID_IMiniport) || IsEqualGUIDAligned(iid, IID_IMiniportWaveRT); }
    STDMETHODIMP_(NTSTATUS) Init(_In_ PUNKNOWN UnknownAdapter, _In_ PRESOURCELIST ResourceList, _In_ PPORTWAVERT Port) override {
        UNREFERENCED_PARAMETER(UnknownAdapter); UNREFERENCED_PARAMETER(ResourceList);
        if (!Port) return STATUS_INVALID_PARAMETER;
        m_Port = Port; m_Port->AddRef(); return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) override {
        if (!Description) return STATUS_INVALID_PARAMETER;
        *Description = &g_MicWaveFilterDesc; return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(
        _In_ ULONG PinId, _In_ PKSDATARANGE DataRange, _In_ PKSDATARANGE MatchingDataRange,
        _In_ ULONG OutputBufferLength, _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
        _Out_ PULONG ResultantFormatLength
    ) override {
        UNREFERENCED_PARAMETER(MatchingDataRange);
        if (!DataRange || !ResultantFormatLength || PinId != 1U) return STATUS_NOT_IMPLEMENTED;
        if ((!IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidFmtAudio) && !IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidWildcard)) ||
            (!IsEqualGUIDAligned(DataRange->SubFormat, g_GuidSubPcm) && !IsEqualGUIDAligned(DataRange->SubFormat, g_GuidWildcard)) ||
            DataRange->FormatSize < sizeof(KSDATARANGE_AUDIO))
            return STATUS_NO_MATCH;
        const KSDATARANGE_AUDIO *ar = (const KSDATARANGE_AUDIO *)DataRange;
        if (ar->MaximumChannels < CAIHONG_AUD_CHANNELS || ar->MinimumBitsPerSample > CAIHONG_AUD_BITS ||
            ar->MaximumBitsPerSample < CAIHONG_AUD_BITS || ar->MinimumSampleFrequency > CAIHONG_AUD_RATE ||
            ar->MaximumSampleFrequency < CAIHONG_AUD_RATE)
            return STATUS_NO_MATCH;
        const ULONG needSize = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
        *ResultantFormatLength = needSize;
        if (OutputBufferLength == 0U) return STATUS_BUFFER_OVERFLOW;
        if (OutputBufferLength < needSize || !ResultantFormat) return STATUS_BUFFER_TOO_SMALL;
        KSDATAFORMAT_WAVEFORMATEXTENSIBLE *out = (KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)ResultantFormat;
        RtlZeroMemory(out, needSize);
        out->DataFormat.FormatSize = needSize;
        out->DataFormat.MajorFormat = g_GuidFmtAudio;
        out->DataFormat.SubFormat = g_GuidSubPcm;
        out->DataFormat.Specifier = g_GuidSpecWfx;
        out->DataFormat.SampleSize = CAIHONG_AUD_BLOCK_ALIGN;
        out->WaveFormatExt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        out->WaveFormatExt.Format.nChannels = CAIHONG_AUD_CHANNELS;
        out->WaveFormatExt.Format.nSamplesPerSec = CAIHONG_AUD_RATE;
        out->WaveFormatExt.Format.wBitsPerSample = CAIHONG_AUD_BITS;
        out->WaveFormatExt.Format.nBlockAlign = CAIHONG_AUD_BLOCK_ALIGN;
        out->WaveFormatExt.Format.nAvgBytesPerSec = CAIHONG_AUD_AVG_BPS;
        out->WaveFormatExt.Format.cbSize = 22U;
        out->WaveFormatExt.Samples.wValidBitsPerSample = CAIHONG_AUD_BITS;
        out->WaveFormatExt.dwChannelMask = KSAUDIO_SPEAKER_STEREO;
        out->WaveFormatExt.SubFormat = g_GuidSubPcm;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) GetDeviceDescription(_Out_ PDEVICE_DESCRIPTION DeviceDescription) override {
        UNREFERENCED_PARAMETER(DeviceDescription); return STATUS_NOT_SUPPORTED;
    }
    STDMETHODIMP_(NTSTATUS) NewStream(_Out_ PMINIPORTWAVERTSTREAM *Stream, _In_ PPORTWAVERTSTREAM PortStream, _In_ ULONG Pin, _In_ BOOLEAN Capture, _In_ PKSDATAFORMAT DataFormat) override {
        if (!Stream || !PortStream || Pin != 1U || !Capture) return STATUS_INVALID_PARAMETER;
        *Stream = NULL;
        CCaihongMicWaveRTStream *s = CCaihongMicWaveRTStream::Create(m_Hw, PortStream);
        if (!s) return STATUS_INSUFFICIENT_RESOURCES;
        NTSTATUS st = s->SetFormat(DataFormat);
        if (!NT_SUCCESS(st)) { s->Release(); return st; }
        *Stream = s;
        return STATUS_SUCCESS;
    }
};

static NTSTATUS MicTopoPropVolume(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        const ULONG fullSize = sizeof(KSPROPERTY_DESCRIPTION) + sizeof(KSPROPERTY_MEMBERSHEADER) + (CAIHONG_AUD_CHANNELS * sizeof(KSPROPERTY_STEPPING_LONG));
        if (Req->ValueSize == 0U) { Req->ValueSize = fullSize; return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) { *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT; Req->ValueSize = sizeof(ULONG); return STATUS_SUCCESS; }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize = fullSize;
            desc->PropTypeSet.Set = g_GuidPropTypeGen; desc->PropTypeSet.Id = VT_I4; desc->PropTypeSet.Flags = 0;
            desc->MembersListCount = 1U; desc->Reserved = 0U;
            if (Req->ValueSize >= fullSize) {
                PKSPROPERTY_MEMBERSHEADER mh = (PKSPROPERTY_MEMBERSHEADER)(desc + 1);
                mh->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
                mh->MembersSize = sizeof(KSPROPERTY_STEPPING_LONG);
                mh->MembersCount = CAIHONG_AUD_CHANNELS;
                mh->Flags = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL;
                PKSPROPERTY_STEPPING_LONG rng = (PKSPROPERTY_STEPPING_LONG)(mh + 1);
                for (ULONG i = 0; i < CAIHONG_AUD_CHANNELS; i++) {
                    rng[i].SteppingDelta = (ULONG)CAIHONG_VOL_STEP_DB_FIXED;
                    rng[i].Reserved = 0;
                    rng[i].Bounds.SignedMinimum = CAIHONG_VOL_MIN_DB_FIXED;
                    rng[i].Bounds.SignedMaximum = CAIHONG_VOL_MAX_DB_FIXED;
                }
                Req->ValueSize = fullSize;
            } else Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = fullSize; return STATUS_BUFFER_TOO_SMALL;
    }
    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)CAIHONG_AUD_CHANNELS) return STATUS_INVALID_PARAMETER;
    if (Req->ValueSize < sizeof(LONG) || !Req->Value) { Req->ValueSize = sizeof(LONG); return STATUS_BUFFER_TOO_SMALL; }
    if (Req->Verb & KSPROPERTY_TYPE_GET) { *(PLONG)Req->Value = CaihongAudHwCapGetVolume(g_Hw, ch); Req->ValueSize = sizeof(LONG); return STATUS_SUCCESS; }
    if (Req->Verb & KSPROPERTY_TYPE_SET) { CaihongAudHwCapSetVolume(g_Hw, ch, *(PLONG)Req->Value); return STATUS_SUCCESS; }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS MicTopoPropMute(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize == 0U) { Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION); return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) { *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT; Req->ValueSize = sizeof(ULONG); return STATUS_SUCCESS; }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize = sizeof(KSPROPERTY_DESCRIPTION);
            desc->PropTypeSet.Set = g_GuidPropTypeGen; desc->PropTypeSet.Id = VT_BOOL; desc->PropTypeSet.Flags = 0;
            desc->MembersListCount = 0; desc->Reserved = 0;
            Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION); return STATUS_BUFFER_TOO_SMALL;
    }
    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)CAIHONG_AUD_CHANNELS) return STATUS_INVALID_PARAMETER;
    if (Req->ValueSize < sizeof(BOOL) || !Req->Value) { Req->ValueSize = sizeof(BOOL); return STATUS_BUFFER_TOO_SMALL; }
    if (Req->Verb & KSPROPERTY_TYPE_GET) { *(PBOOL)Req->Value = CaihongAudHwCapGetMute(g_Hw, ch) ? TRUE : FALSE; Req->ValueSize = sizeof(BOOL); return STATUS_SUCCESS; }
    if (Req->Verb & KSPROPERTY_TYPE_SET) { CaihongAudHwCapSetMute(g_Hw, ch, (*(PBOOL)Req->Value != 0) ? TRUE : FALSE); return STATUS_SUCCESS; }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS MicTopoPropJack(_In_ PPCPROPERTY_REQUEST Req) {
    ULONG pinId = (Req->InstanceSize >= sizeof(ULONG) && Req->Instance) ? *(PULONG)Req->Instance : (ULONG)-1;
    if (pinId != 0U) return STATUS_INVALID_PARAMETER;
    const ULONG needSize = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) { *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT; Req->ValueSize = sizeof(ULONG); return STATUS_SUCCESS; }
        Req->ValueSize = sizeof(ULONG); return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize == 0U) { Req->ValueSize = needSize; return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize < needSize || !Req->Value) { Req->ValueSize = needSize; return STATUS_BUFFER_TOO_SMALL; }
        PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)Req->Value;
        mi->Size = needSize; mi->Count = 1U;
        PKSJACK_DESCRIPTION jd = (PKSJACK_DESCRIPTION)(mi + 1);
        jd->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
        jd->Color = 0U; jd->ConnectionType = eConnTypeUnknown;
        jd->GeoLocation = eGeoLocTop; jd->GenLocation = eGenLocInternal;
        jd->PortConnection = ePortConnIntegratedDevice; jd->IsConnected = TRUE;
        Req->ValueSize = needSize;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static const PCPROPERTY_ITEM g_MicTopoVolProps[] = {
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_VOLUMELEVEL, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, MicTopoPropVolume },
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_CPU_RESOURCES, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropCpuResources }
};
static const PCAUTOMATION_TABLE g_MicTopoVolAuto = { sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_MicTopoVolProps), g_MicTopoVolProps, 0, 0, NULL, 0, 0, NULL, 0 };
static const PCPROPERTY_ITEM g_MicTopoMuteProps[] = {
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_MUTE, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, MicTopoPropMute },
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_CPU_RESOURCES, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropCpuResources }
};
static const PCAUTOMATION_TABLE g_MicTopoMuteAuto = { sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_MicTopoMuteProps), g_MicTopoMuteProps, 0, 0, NULL, 0, 0, NULL, 0 };
static const PCPROPERTY_ITEM g_MicTopoFilterProps[] = {
    { &g_GuidPropJack, KSPROPERTY_JACK_DESCRIPTION, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, MicTopoPropJack }
};
static const PCAUTOMATION_TABLE g_MicTopoFilterAuto = { sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_MicTopoFilterProps), g_MicTopoFilterProps, 0, 0, NULL, 0, 0, NULL, 0 };

static const PCPIN_DESCRIPTOR g_MicTopoPins[] = {
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
      KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &g_GuidNodeMicArr, NULL, 0 } },
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
      KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &g_GuidCatAudio, NULL, 0 } }
};
static const PCNODE_DESCRIPTOR g_MicTopoNodes[] = {
    { 0, &g_MicTopoVolAuto,  &g_GuidNodeVolume, NULL },
    { 0, &g_MicTopoMuteAuto, &g_GuidNodeMute,   NULL }
};
static const PCCONNECTION_DESCRIPTOR g_MicTopoConnections[] = {
    { PCFILTER_NODE, 0, 0, KSNODEPIN_STANDARD_IN },
    { 0, KSNODEPIN_STANDARD_OUT, 1, KSNODEPIN_STANDARD_IN },
    { 1, KSNODEPIN_STANDARD_OUT, PCFILTER_NODE, 1 }
};
static PCFILTER_DESCRIPTOR g_MicTopoFilterDesc = {
    0, &g_MicTopoFilterAuto,
    sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(g_MicTopoPins), g_MicTopoPins,
    sizeof(PCNODE_DESCRIPTOR), RTL_NUMBER_OF(g_MicTopoNodes), g_MicTopoNodes,
    RTL_NUMBER_OF(g_MicTopoConnections), g_MicTopoConnections,
    RTL_NUMBER_OF(g_TopoCategories), g_TopoCategories
};

class CCaihongMicTopologyMiniport : public CCaihongUnknown<CCaihongMicTopologyMiniport, IMiniportTopology> {
private:
    PPORTTOPOLOGY m_Port;
public:
    CCaihongMicTopologyMiniport() : m_Port(NULL) {}
    ~CCaihongMicTopologyMiniport() { if (m_Port) { m_Port->Release(); m_Port = NULL; } }
    bool MatchesIID(REFIID iid) const { return IsEqualGUIDAligned(iid, IID_IMiniport) || IsEqualGUIDAligned(iid, IID_IMiniportTopology); }
    STDMETHODIMP_(NTSTATUS) Init(_In_ PUNKNOWN UnknownAdapter, _In_ PRESOURCELIST ResourceList, _In_ PPORTTOPOLOGY Port) override {
        UNREFERENCED_PARAMETER(UnknownAdapter); UNREFERENCED_PARAMETER(ResourceList);
        if (!Port) return STATUS_INVALID_PARAMETER;
        m_Port = Port; m_Port->AddRef(); return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) override {
        if (!Description) return STATUS_INVALID_PARAMETER;
        *Description = &g_MicTopoFilterDesc; return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(_In_ ULONG PinId, _In_ PKSDATARANGE DataRange, _In_ PKSDATARANGE MatchingDataRange, _In_ ULONG OutputBufferLength, _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat, _Out_ PULONG ResultantFormatLength) override {
        UNREFERENCED_PARAMETER(PinId); UNREFERENCED_PARAMETER(DataRange); UNREFERENCED_PARAMETER(MatchingDataRange);
        UNREFERENCED_PARAMETER(OutputBufferLength); UNREFERENCED_PARAMETER(ResultantFormat); UNREFERENCED_PARAMETER(ResultantFormatLength);
        return STATUS_NOT_IMPLEMENTED;
    }
};

/* ============================================================================
 * Adapter StartDevice / AddDevice / PnP / Unload / DriverEntry
 * ========================================================================== */
static NTSTATUS CaihongAudioStartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP           Irp,
    _In_ PRESOURCELIST  ResourceList
) {
    NTSTATUS st = STATUS_SUCCESS;
    if (!g_Hw) {
        st = CaihongAudHwCreate(&g_Hw);
        if (!NT_SUCCESS(st)) return st;
    }

    PPORT pWavePort = NULL, pTopoPort = NULL, pMicWavePort = NULL, pMicTopoPort = NULL;
    CCaihongWaveRTMiniport *pWaveMini = NULL;
    CCaihongTopologyMiniport *pTopoMini = NULL;
    CCaihongMicWaveRTMiniport *pMicWaveMini = NULL;
    CCaihongMicTopologyMiniport *pMicTopoMini = NULL;

    st = PcNewPort(&pWavePort, CLSID_PortWaveRT);
    if (!NT_SUCCESS(st)) goto cleanup;
    pWaveMini = CCaihongWaveRTMiniport::Create(g_Hw);
    if (!pWaveMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pWavePort->Init(DeviceObject, Irp, pWaveMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"WaveSpeaker", pWavePort);
    if (!NT_SUCCESS(st)) goto cleanup;

    st = PcNewPort(&pTopoPort, CLSID_PortTopology);
    if (!NT_SUCCESS(st)) goto cleanup;
    pTopoMini = CCaihongTopologyMiniport::Create();
    if (!pTopoMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pTopoPort->Init(DeviceObject, Irp, pTopoMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"TopoSpeaker", pTopoPort);
    if (!NT_SUCCESS(st)) goto cleanup;

    st = PcRegisterPhysicalConnection(DeviceObject, pWavePort, 1U, pTopoPort, 0U);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* Register Mic Capture subdevices non-fatally so Speakers always work */
    {
        NTSTATUS mst = PcNewPort(&pMicWavePort, CLSID_PortWaveRT);
        if (NT_SUCCESS(mst)) {
            pMicWaveMini = CCaihongMicWaveRTMiniport::Create(g_Hw);
            mst = pMicWaveMini ? pMicWavePort->Init(DeviceObject, Irp, pMicWaveMini, NULL, ResourceList) : STATUS_INSUFFICIENT_RESOURCES;
        }
        if (NT_SUCCESS(mst)) mst = PcRegisterSubdevice(DeviceObject, L"WaveMic", pMicWavePort);
        if (NT_SUCCESS(mst)) mst = PcNewPort(&pMicTopoPort, CLSID_PortTopology);
        if (NT_SUCCESS(mst)) {
            pMicTopoMini = CCaihongMicTopologyMiniport::Create();
            mst = pMicTopoMini ? pMicTopoPort->Init(DeviceObject, Irp, pMicTopoMini, NULL, ResourceList) : STATUS_INSUFFICIENT_RESOURCES;
        }
        if (NT_SUCCESS(mst)) mst = PcRegisterSubdevice(DeviceObject, L"TopoMic", pMicTopoPort);
        if (NT_SUCCESS(mst)) mst = PcRegisterPhysicalConnection(DeviceObject, pMicTopoPort, 1U, pMicWavePort, 0U);
        CaihongAudLogKv("[DRV] CaihongAudio v1.2.9.0 StartDevice Spk=OK MicSt=", (ULONG)mst, 0, 0, 0);
    }

cleanup:
    if (pMicTopoMini) pMicTopoMini->Release();
    if (pMicWaveMini) pMicWaveMini->Release();
    if (pMicTopoPort) pMicTopoPort->Release();
    if (pMicWavePort) pMicWavePort->Release();
    if (pTopoMini) pTopoMini->Release();
    if (pWaveMini) pWaveMini->Release();
    if (pTopoPort) pTopoPort->Release();
    if (pWavePort) pWavePort->Release();
    return st;
}

static NTSTATUS CaihongAudioAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo) {
    return PcAddAdapterDevice(DriverObject, Pdo, CaihongAudioStartDevice, 8U, 0U);
}

static NTSTATUS CaihongAudioPnp(_In_ PDEVICE_OBJECT Dev, _In_ PIRP Irp) {
    PIO_STACK_LOCATION isl = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = isl ? isl->MinorFunction : 0U;
    NTSTATUS st = g_PcPnpDispatch ? g_PcPnpDispatch(Dev, Irp) : PcDispatchIrp(Dev, Irp);
    if (minor == IRP_MN_REMOVE_DEVICE && g_Hw) {
        CaihongAudHwDestroy(g_Hw);
        g_Hw = NULL;
    }
    return st;
}

static VOID CaihongAudioUnload(_In_ PDRIVER_OBJECT Drv) {
    if (g_Hw) {
        CaihongAudHwDestroy(g_Hw);
        g_Hw = NULL;
    }
    if (g_PcUnload) g_PcUnload(Drv);
}

extern "C" NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath) {
    NTSTATUS st = PcInitializeAdapterDriver(DriverObject, RegistryPath, CaihongAudioAddDevice);
    if (NT_SUCCESS(st)) {
        g_PcPnpDispatch = DriverObject->MajorFunction[IRP_MJ_PNP];
        DriverObject->MajorFunction[IRP_MJ_PNP] = CaihongAudioPnp;
        g_PcUnload = DriverObject->DriverUnload;
        DriverObject->DriverUnload = CaihongAudioUnload;
    }
    return st;
}
