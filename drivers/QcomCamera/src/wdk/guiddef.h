#pragma once
#ifndef GUID_DEFINED_SHIM
#define GUID_DEFINED_SHIM

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID, *LPGUID;
typedef const GUID *LPCGUID, *REFGUID;

#ifdef INITGUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    const GUID name = { (uint32_t)(l), (uint16_t)(w1), (uint16_t)(w2), \
                        { (b1), (b2), (b3), (b4), (b5), (b6), (b7), (b8) } }
#else
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    extern const GUID name
#endif

#ifndef STATICGUIDOF
#define STATICGUIDOF(guid) STATIC_##guid
#endif

#define STATIC_GUID_NULL \
    { 0x00000000, 0x0000, 0x0000, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } }
static const GUID GUID_NULL = STATIC_GUID_NULL;

#define STATIC_KSDATAFORMAT_TYPE_VIDEO \
    { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } }
static const GUID KSDATAFORMAT_TYPE_VIDEO = STATIC_KSDATAFORMAT_TYPE_VIDEO;

#define STATIC_KSDATAFORMAT_SPECIFIER_VIDEOINFO \
    { 0x05589f80, 0xc356, 0x11ce, { 0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a } }
static const GUID KSDATAFORMAT_SPECIFIER_VIDEOINFO = STATIC_KSDATAFORMAT_SPECIFIER_VIDEOINFO;

#define STATIC_KSMEMORY_TYPE_KERNEL_NONPAGED \
    { 0x4a6d5fc4, 0x7895, 0x11d1, { 0xb0, 0x69, 0x00, 0xa0, 0xc9, 0x06, 0x28, 0x02 } }
static const GUID KSMEMORY_TYPE_KERNEL_NONPAGED = STATIC_KSMEMORY_TYPE_KERNEL_NONPAGED;

#define STATIC_KS_TYPE_DONT_CARE STATIC_GUID_NULL

#define STATIC_KSCATEGORY_VIDEO \
    { 0x6994AD05, 0x93EF, 0x11D0, { 0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } }
static const GUID KSCATEGORY_VIDEO = STATIC_KSCATEGORY_VIDEO;

#define STATIC_KSCATEGORY_CAPTURE \
    { 0x65E8773D, 0x8F56, 0x11D0, { 0xA3, 0xB9, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } }
static const GUID KSCATEGORY_CAPTURE = STATIC_KSCATEGORY_CAPTURE;

#define STATIC_PINNAME_VIDEO_CAPTURE \
    { 0xFB6C4281, 0x0353, 0x11d1, { 0x90, 0x5F, 0x00, 0x00, 0xC0, 0xCC, 0x16, 0xBA } }
static const GUID PINNAME_VIDEO_CAPTURE = STATIC_PINNAME_VIDEO_CAPTURE;

#endif /* GUID_DEFINED_SHIM */