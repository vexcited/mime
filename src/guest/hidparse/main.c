#include <mime/ddk.h>
#include "rtl.h"

#define HIDP_POOL_TAG 0x50646948u
#define HIDP_SIG0 0x50646948u
#define HIDP_SIG1 0x52444B20u

#define HEADER_SIZE 44u
#define CAP_SIZE 104u
#define NODE_SIZE 16u
#define MAX_USAGES 256u
#define MAX_DEPTH 32u

#define HIDP_LINK_COLLECTION_ROOT ((USHORT)-1)
#define HIDP_LINK_COLLECTION_UNSPECIFIED ((USHORT)0)

#define HIDP_STATUS_SUCCESS ((NTSTATUS)0x00110000L)
#define HIDP_STATUS_NULL ((NTSTATUS)0x80110001L)
#define HIDP_STATUS_INVALID_PREPARSED_DATA ((NTSTATUS)0xC0110001L)
#define HIDP_STATUS_INVALID_REPORT_TYPE ((NTSTATUS)0xC0110002L)
#define HIDP_STATUS_INVALID_REPORT_LENGTH ((NTSTATUS)0xC0110003L)
#define HIDP_STATUS_USAGE_NOT_FOUND ((NTSTATUS)0xC0110004L)
#define HIDP_STATUS_VALUE_OUT_OF_RANGE ((NTSTATUS)0xC0110005L)
#define HIDP_STATUS_BAD_LOG_PHY_VALUES ((NTSTATUS)0xC0110006L)
#define HIDP_STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0110007L)
#define HIDP_STATUS_INTERNAL_ERROR ((NTSTATUS)0xC0110008L)
#define HIDP_STATUS_I8042_TRANS_UNKNOWN ((NTSTATUS)0xC0110009L)
#define HIDP_STATUS_INCOMPATIBLE_REPORT_ID ((NTSTATUS)0xC011000AL)
#define HIDP_STATUS_NOT_VALUE_ARRAY ((NTSTATUS)0xC011000BL)
#define HIDP_STATUS_IS_VALUE_ARRAY ((NTSTATUS)0xC011000CL)
#define HIDP_STATUS_DATA_INDEX_NOT_FOUND ((NTSTATUS)0xC011000DL)
#define HIDP_STATUS_DATA_INDEX_OUT_OF_RANGE ((NTSTATUS)0xC011000EL)
#define HIDP_STATUS_BUTTON_NOT_PRESSED ((NTSTATUS)0xC011000FL)
#define HIDP_STATUS_REPORT_DOES_NOT_EXIST ((NTSTATUS)0xC0110010L)
#define HIDP_STATUS_NOT_IMPLEMENTED ((NTSTATUS)0xC0110020L)
#define HIDP_STATUS_NOT_BUTTON_ARRAY ((NTSTATUS)0xC0110021L)

#ifndef STATUS_COULD_NOT_INTERPRET
#define STATUS_COULD_NOT_INTERPRET ((NTSTATUS)0xC00000B9L)
#endif

#define HID_USAGE_PAGE_GENERIC ((USAGE)0x01)
#define HID_USAGE_PAGE_KEYBOARD ((USAGE)0x07)
#define HID_USAGE_PAGE_CONSUMER ((USAGE)0x0C)

#define HID_USAGE_GENERIC_SYSCTL_POWER ((USAGE)0x81)
#define HID_USAGE_GENERIC_SYSCTL_SLEEP ((USAGE)0x82)
#define HID_USAGE_GENERIC_SYSCTL_WAKE ((USAGE)0x83)

#define SYS_BUTTON_POWER 0x00000001u
#define SYS_BUTTON_SLEEP 0x00000002u
#define SYS_BUTTON_WAKE 0x80000000u

typedef USHORT USAGE, *PUSAGE;
typedef PUCHAR PHIDP_REPORT_DESCRIPTOR;
typedef struct _HIDP_PREPARSED_DATA *PHIDP_PREPARSED_DATA;

typedef enum _HIDP_REPORT_TYPE {
  HidP_Input = 0,
  HidP_Output = 1,
  HidP_Feature = 2,
} HIDP_REPORT_TYPE;

typedef enum _HIDP_KEYBOARD_DIRECTION {
  HidP_Keyboard_Break = 0,
  HidP_Keyboard_Make = 1,
} HIDP_KEYBOARD_DIRECTION;

typedef struct _HIDP_CAPS {
  USAGE Usage;
  USAGE UsagePage;
  USHORT InputReportByteLength;
  USHORT OutputReportByteLength;
  USHORT FeatureReportByteLength;
  USHORT Reserved[17];
  USHORT NumberLinkCollectionNodes;
  USHORT NumberInputButtonCaps;
  USHORT NumberInputValueCaps;
  USHORT NumberInputDataIndices;
  USHORT NumberOutputButtonCaps;
  USHORT NumberOutputValueCaps;
  USHORT NumberOutputDataIndices;
  USHORT NumberFeatureButtonCaps;
  USHORT NumberFeatureValueCaps;
  USHORT NumberFeatureDataIndices;
} HIDP_CAPS, *PHIDP_CAPS;

typedef struct _HIDP_CAPS_RANGE {
  USAGE UsageMin;
  USAGE UsageMax;
  USHORT StringMin;
  USHORT StringMax;
  USHORT DesignatorMin;
  USHORT DesignatorMax;
  USHORT DataIndexMin;
  USHORT DataIndexMax;
} HIDP_CAPS_RANGE;

typedef struct _HIDP_CAPS_NOT_RANGE {
  USAGE Usage;
  USAGE Reserved1;
  USHORT StringIndex;
  USHORT Reserved2;
  USHORT DesignatorIndex;
  USHORT Reserved3;
  USHORT DataIndex;
  USHORT Reserved4;
} HIDP_CAPS_NOT_RANGE;

typedef struct _HIDP_BUTTON_CAPS {
  USAGE UsagePage;
  UCHAR ReportID;
  BOOLEAN IsAlias;
  USHORT BitField;
  USHORT LinkCollection;
  USAGE LinkUsage;
  USAGE LinkUsagePage;
  BOOLEAN IsRange;
  BOOLEAN IsStringRange;
  BOOLEAN IsDesignatorRange;
  BOOLEAN IsAbsolute;
  USHORT ReportCount;
  USHORT Reserved2;
  ULONG Reserved[9];
  union {
    HIDP_CAPS_RANGE Range;
    HIDP_CAPS_NOT_RANGE NotRange;
  };
} HIDP_BUTTON_CAPS, *PHIDP_BUTTON_CAPS;

typedef struct _HIDP_VALUE_CAPS {
  USAGE UsagePage;
  UCHAR ReportID;
  BOOLEAN IsAlias;
  USHORT BitField;
  USHORT LinkCollection;
  USAGE LinkUsage;
  USAGE LinkUsagePage;
  BOOLEAN IsRange;
  BOOLEAN IsStringRange;
  BOOLEAN IsDesignatorRange;
  BOOLEAN IsAbsolute;
  BOOLEAN HasNull;
  UCHAR Reserved;
  USHORT BitSize;
  USHORT ReportCount;
  USHORT Reserved2[5];
  ULONG UnitsExp;
  ULONG Units;
  LONG LogicalMin;
  LONG LogicalMax;
  LONG PhysicalMin;
  LONG PhysicalMax;
  union {
    HIDP_CAPS_RANGE Range;
    HIDP_CAPS_NOT_RANGE NotRange;
  };
} HIDP_VALUE_CAPS, *PHIDP_VALUE_CAPS;

typedef struct _HIDP_LINK_COLLECTION_NODE {
  USAGE LinkUsage;
  USAGE LinkUsagePage;
  USHORT Parent;
  USHORT NumberOfChildren;
  USHORT NextSibling;
  USHORT FirstChild;
  ULONG CollectionType : 8;
  ULONG IsAlias : 1;
  ULONG Reserved : 23;
  PVOID UserContext;
} HIDP_LINK_COLLECTION_NODE, *PHIDP_LINK_COLLECTION_NODE;

typedef struct _HIDP_DATA {
  USHORT DataIndex;
  USHORT Reserved;
  union {
    ULONG RawValue;
    BOOLEAN On;
  };
} HIDP_DATA, *PHIDP_DATA;

typedef struct _USAGE_AND_PAGE {
  USAGE Usage;
  USAGE UsagePage;
} USAGE_AND_PAGE, *PUSAGE_AND_PAGE;

typedef struct _HIDP_BUTTON_ARRAY_DATA {
  USHORT ArrayIndex;
  BOOLEAN On;
} HIDP_BUTTON_ARRAY_DATA, *PHIDP_BUTTON_ARRAY_DATA;

typedef struct _HIDP_UNKNOWN_TOKEN {
  UCHAR Token;
  UCHAR Reserved[3];
  ULONG BitField;
} HIDP_UNKNOWN_TOKEN, *PHIDP_UNKNOWN_TOKEN;

typedef struct _HIDP_EXTENDED_ATTRIBUTES {
  UCHAR NumGlobalUnknowns;
  UCHAR Reserved[3];
  PHIDP_UNKNOWN_TOKEN GlobalUnknowns;
  ULONG Data[1];
} HIDP_EXTENDED_ATTRIBUTES, *PHIDP_EXTENDED_ATTRIBUTES;

typedef union _HIDP_KEYBOARD_MODIFIER_STATE {
  struct {
    ULONG LeftControl : 1;
    ULONG LeftShift : 1;
    ULONG LeftAlt : 1;
    ULONG LeftGUI : 1;
    ULONG RightControl : 1;
    ULONG RightShift : 1;
    ULONG RightAlt : 1;
    ULONG RightGUI : 1;
    ULONG CapsLock : 1;
    ULONG ScrollLock : 1;
    ULONG NumLock : 1;
    ULONG Reserved : 21;
  };
  ULONG ul;
} HIDP_KEYBOARD_MODIFIER_STATE, *PHIDP_KEYBOARD_MODIFIER_STATE;

typedef BOOLEAN(NTAPI *PHIDP_INSERT_SCANCODES)(
  PVOID context,
  PCHAR codes,
  ULONG length
);

typedef struct _HIDP_COLLECTION_DESC {
  USAGE UsagePage;
  USAGE Usage;
  UCHAR CollectionNumber;
  UCHAR Reserved[15];
  USHORT InputLength;
  USHORT OutputLength;
  USHORT FeatureLength;
  USHORT PreparsedDataLength;
  PHIDP_PREPARSED_DATA PreparsedData;
} HIDP_COLLECTION_DESC, *PHIDP_COLLECTION_DESC;

typedef struct _HIDP_REPORT_IDS {
  UCHAR ReportID;
  UCHAR CollectionNumber;
  USHORT InputLength;
  USHORT OutputLength;
  USHORT FeatureLength;
} HIDP_REPORT_IDS, *PHIDP_REPORT_IDS;

typedef struct _HIDP_GETCOLDESC_DBG {
  ULONG BreakOffset;
  ULONG ErrorCode;
  ULONG Args[6];
} HIDP_GETCOLDESC_DBG, *PHIDP_GETCOLDESC_DBG;

typedef struct _HIDP_DEVICE_DESC {
  PHIDP_COLLECTION_DESC CollectionDesc;
  ULONG CollectionDescLength;
  PHIDP_REPORT_IDS ReportIDs;
  ULONG ReportIDsLength;
  HIDP_GETCOLDESC_DBG Dbg;
} HIDP_DEVICE_DESC, *PHIDP_DEVICE_DESC;

static_assert(sizeof(HIDP_CAPS) == 0x40, "HIDP_CAPS size");
static_assert(sizeof(HIDP_BUTTON_CAPS) == 0x48, "HIDP_BUTTON_CAPS size");
static_assert(sizeof(HIDP_VALUE_CAPS) == 0x48, "HIDP_VALUE_CAPS size");
static_assert(sizeof(HIDP_LINK_COLLECTION_NODE) == 0x18, "NODE size");
static_assert(sizeof(HIDP_DATA) == 0x08, "HIDP_DATA size");
static_assert(sizeof(USAGE_AND_PAGE) == 0x04, "USAGE_AND_PAGE size");
static_assert(sizeof(HIDP_BUTTON_ARRAY_DATA) == 0x04, "ARRAY_DATA size");
static_assert(sizeof(HIDP_EXTENDED_ATTRIBUTES) == 0x18, "EXT_ATTR size");
static_assert(sizeof(HIDP_COLLECTION_DESC) == 0x28, "COLLECTION_DESC size");
static_assert(sizeof(HIDP_REPORT_IDS) == 0x08, "REPORT_IDS size");
static_assert(sizeof(HIDP_GETCOLDESC_DBG) == 0x20, "GETCOLDESC_DBG size");
static_assert(sizeof(HIDP_DEVICE_DESC) == 0x40, "DEVICE_DESC size");

enum {
  T_INPUT = 0,
  T_OUTPUT = 1,
  T_FEATURE = 2,
};

enum {
  CAP_ARRAY_MORE = 0x1u,
  CAP_CONSTANT = 0x2u,
  CAP_BUTTON = 0x4u,
  CAP_ABSOLUTE = 0x8u,
  CAP_RANGE = 0x10u,
  CAP_ALIAS = 0x20u,
  CAP_STRING_RANGE = 0x40u,
  CAP_DESIGNATOR_RANGE = 0x80u,
};

typedef const UCHAR *BLOB;

static USHORT get16(const UCHAR *p)
{
  return (USHORT)((ULONG)p[0] | ((ULONG)p[1] << 8));
}

static ULONG get32(const UCHAR *p)
{
  return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) |
         ((ULONG)p[3] << 24);
}

static void put16(PUCHAR p, ULONG v)
{
  p[0] = (UCHAR)v;
  p[1] = (UCHAR)(v >> 8);
}

static void put32(PUCHAR p, ULONG v)
{
  put16(p, v);
  put16(p + 2, v >> 16);
}

static BOOLEAN signed_ok(BLOB b)
{
  return b && get32(b) == HIDP_SIG0 && get32(b + 4) == HIDP_SIG1;
}

static BOOLEAN loosely_signed(BLOB b)
{
  return b && (get32(b) == HIDP_SIG0 || get32(b + 4) == HIDP_SIG1);
}

typedef struct _CAP {
  USHORT Page;
  UCHAR ReportId;
  UCHAR BitPosition;
  USHORT BitSize;
  USHORT ReportCount;
  USHORT BytePosition;
  USHORT BitCount;
  ULONG BitField;
  USHORT Link;
  USHORT LinkPage;
  USHORT LinkUsage;
  ULONG Flags;
  USHORT UsageMin;
  USHORT UsageMax;
  USHORT DataMin;
  USHORT DataMax;
  BOOLEAN HasNull;
  LONG LogicalMin;
  LONG LogicalMax;
  LONG PhysicalMin;
  LONG PhysicalMax;
  ULONG Units;
  ULONG UnitsExp;
  const UCHAR *Raw;
} CAP;

typedef struct _KIND {
  USHORT First;
  USHORT Count;
  USHORT Last;
  USHORT Length;
} KIND;

static CAP cap_read(BLOB b, ULONG index)
{
  const UCHAR *c = b + HEADER_SIZE + CAP_SIZE * index;
  CAP r = {};

  r.Raw = c;
  r.Page = get16(c);
  r.ReportId = c[2];
  r.BitPosition = c[3];
  r.BitSize = get16(c + 4);
  r.ReportCount = get16(c + 6);
  r.BytePosition = get16(c + 8);
  r.BitCount = get16(c + 10);
  r.BitField = get32(c + 12);
  r.Link = get16(c + 18);
  r.LinkPage = get16(c + 20);
  r.LinkUsage = get16(c + 22);
  r.Flags = get32(c + 24);
  r.UsageMin = get16(c + 60);
  r.UsageMax = get16(c + 62);
  r.DataMin = get16(c + 72);
  r.DataMax = get16(c + 74);

  if (r.Flags & CAP_BUTTON) {
    r.LogicalMin = (LONG)get32(c + 76);
    r.LogicalMax = (LONG)get32(c + 80);
  }
  else {
    r.HasNull = c[76];
    r.LogicalMin = (LONG)get32(c + 80);
    r.LogicalMax = (LONG)get32(c + 84);
    r.PhysicalMin = (LONG)get32(c + 88);
    r.PhysicalMax = (LONG)get32(c + 92);
  }

  r.Units = get32(c + 96);
  r.UnitsExp = get32(c + 100);
  return r;
}

static BOOLEAN kind_of(BLOB b, HIDP_REPORT_TYPE type, KIND *k)
{
  if ((ULONG)type > HidP_Feature) {
    return FALSE;
  }

  const UCHAR *p = b + 16 + 8 * (ULONG)type;
  k->First = get16(p);
  k->Count = get16(p + 2);
  k->Last = get16(p + 4);
  k->Length = get16(p + 6);
  return TRUE;
}

static NTSTATUS begin_report(
  BLOB b,
  HIDP_REPORT_TYPE type,
  ULONG report_length,
  KIND *k
)
{
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  if (!kind_of(b, type, k)) {
    return HIDP_STATUS_INVALID_REPORT_TYPE;
  }

  if ((USHORT)report_length != k->Length) {
    return HIDP_STATUS_INVALID_REPORT_LENGTH;
  }

  if (!k->Length) {
    return HIDP_STATUS_REPORT_DOES_NOT_EXIST;
  }

  return HIDP_STATUS_SUCCESS;
}

static BOOLEAN link_matches(USHORT filter, USHORT link)
{
  if (!filter) {
    return TRUE;
  }

  if (filter == HIDP_LINK_COLLECTION_ROOT) {
    return link == 0;
  }

  return filter == link;
}

static BOOLEAN usage_matches(const CAP *c, USAGE usage)
{
  if (c->Flags & CAP_RANGE) {
    return c->UsageMin <= usage && usage <= c->UsageMax;
  }

  return usage == c->UsageMin;
}

static BOOLEAN id_matches(const CAP *c, const UCHAR *report)
{
  return report[0] == 0 || report[0] == c->ReportId;
}

static ULONG field_offset(const CAP *c)
{
  return 8u * c->BytePosition + c->BitPosition;
}

static ULONG read_bits(
  const UCHAR *report,
  ULONG length,
  ULONG offset,
  ULONG size
)
{
  ULONG value = 0;

  for (ULONG i = 0; i < size && i < 32; i++) {
    ULONG bit = offset + i;
    if (bit / 8 < length && ((report[bit / 8] >> (bit % 8)) & 1u)) {
      value |= 1u << i;
    }
  }

  return value;
}

static void write_bits(
  PUCHAR report,
  ULONG length,
  ULONG offset,
  ULONG size,
  ULONG value
)
{
  for (ULONG i = 0; i < size; i++) {
    ULONG bit = offset + i;
    if (bit / 8 >= length) {
      continue;
    }

    UCHAR mask = (UCHAR)(1u << (bit % 8));
    if (i < 32 && ((value >> i) & 1u)) {
      report[bit / 8] |= mask;
    }
    else {
      report[bit / 8] &= (UCHAR)~mask;
    }
  }
}

static BOOLEAN bit_range_in_bounds(
  ULONG offset,
  ULONG size,
  ULONG report_length
)
{
  if (!size) {
    return FALSE;
  }

  USHORT off16 = (USHORT)offset;
  USHORT start_byte = (USHORT)(off16 >> 3);
  LONG end_bit = (LONG)off16 + (LONG)size - 1;
  USHORT end_byte = (USHORT)(end_bit >> 3);

  if (end_byte < start_byte) {
    return FALSE;
  }

  return (ULONG)end_byte < report_length;
}

static ULONG run_end(BLOB b, const KIND *k, ULONG index)
{
  while (index + 1 < k->Last && (cap_read(b, index).Flags & CAP_ARRAY_MORE)) {
    index++;
  }

  return index;
}

static BOOLEAN array_usage(
  BLOB b,
  ULONG first,
  ULONG last,
  ULONG value,
  CAP *found,
  USAGE *usage
)
{
  for (ULONG i = last + 1; i-- > first;) {
    CAP c = cap_read(b, i);
    if (c.Flags & CAP_RANGE) {
      ULONG min = c.UsageMin ? c.UsageMin : 1u;
      ULONG span = c.UsageMax - min + 1u;
      if (value <= span) {
        *usage = (USAGE)(min - 1u + value);
        *found = c;
        return TRUE;
      }

      value -= span;
    }
    else {
      if (value == 1u) {
        *usage = c.UsageMin;
        *found = c;
        return TRUE;
      }

      value--;
    }
  }

  return FALSE;
}

static ULONG array_index(BLOB b, ULONG first, ULONG last, USAGE usage)
{
  ULONG index = 0;

  for (ULONG i = last + 1; i-- > first;) {
    CAP c = cap_read(b, i);
    if (c.Flags & CAP_RANGE) {
      ULONG min = c.UsageMin ? c.UsageMin : 1u;
      if (usage >= min && usage <= c.UsageMax) {
        return index + usage - min + 1u;
      }

      index += c.UsageMax - min + 1u;
    }
    else {
      if (usage == c.UsageMin) {
        return index + 1u;
      }

      index++;
    }
  }

  return 0;
}

static LONG sign_extend(ULONG raw, ULONG bits)
{
  if (!bits || bits >= 32) {
    return (LONG)raw;
  }

  ULONG sign = 1u << (bits - 1);
  return (LONG)((raw ^ sign) - sign);
}

typedef struct _DESC_ITEM {
  UCHAR Prefix;
  ULONG Size;
  ULONG Unsigned;
  LONG Signed;
} DESC_ITEM;

typedef struct _DESC_REPORT {
  UCHAR Id;
  UCHAR Collection;
  BOOLEAN Claimed;
  ULONG Bits[3];
} DESC_REPORT;

typedef struct _DESC_TOKEN {
  UCHAR Token;
  ULONG Data;
} DESC_TOKEN;

typedef struct _DESC_GLOBALS {
  USHORT UsagePage;
  LONG LogicalMin;
  LONG LogicalMax;
  LONG PhysicalMin;
  LONG PhysicalMax;
  LONG UnitExp;
  ULONG Unit;
  ULONG ReportSize;
  ULONG ReportCount;
  LONG Report;
  ULONG Tokens;
  DESC_TOKEN Token[4];
} DESC_GLOBALS;

typedef struct _DESC_USAGE {
  USHORT Page;
  BOOLEAN HasPage;
  BOOLEAN Range;
  BOOLEAN HasUsage;
  BOOLEAN HasMin;
  BOOLEAN HasMax;
  BOOLEAN Alias;
  USHORT Usage;
  USHORT Min;
  USHORT Max;
} DESC_USAGE;

typedef struct _DESC_LOCALS {
  ULONG Count;
  DESC_USAGE Usage[MAX_USAGES];
  BOOLEAN InSet;
  BOOLEAN SetStarted;
  USHORT StringIndex;
  USHORT StringMin;
  USHORT StringMax;
  BOOLEAN StringRange;
  USHORT DesignatorIndex;
  USHORT DesignatorMin;
  USHORT DesignatorMax;
  BOOLEAN DesignatorRange;
} DESC_LOCALS;

typedef struct _DESC_TLC {
  USHORT Caps[3];
  USHORT Nodes;
  PUCHAR Blob;
  ULONG Length;
  USHORT Last[3];
  USHORT NodesUsed;
} DESC_TLC;

typedef struct _DESC_PARSER {
  const UCHAR *Data;
  ULONG Length;
  ULONG Offset;
  ULONG Error;
  POOL_TYPE PoolType;
  DESC_TLC *Tlc;
  ULONG Tlcs;
  DESC_REPORT *Reports;
  ULONG ReportCount;
  ULONG ReportCapacity;
  BOOLEAN UsesIds;
  DESC_GLOBALS Global;
  DESC_GLOBALS Stack[MAX_DEPTH];
  ULONG StackDepth;
  DESC_LOCALS *Local;
} DESC_PARSER;

static NTSTATUS desc_fail(DESC_PARSER *p, ULONG error, NTSTATUS status)
{
  p->Error = error;
  return status;
}

static PVOID desc_zalloc(POOL_TYPE pool_type, SIZE_T size)
{
  SIZE_T bytes = size ? size : 1;
  PVOID ptr = ExAllocatePoolWithTag(pool_type, bytes, HIDP_POOL_TAG);

  if (ptr) {
    memset(ptr, 0, bytes);
  }

  return ptr;
}

static BOOLEAN next_item(DESC_PARSER *p, DESC_ITEM *item, NTSTATUS *status)
{
  *status = STATUS_SUCCESS;
  if (p->Offset >= p->Length) {
    return FALSE;
  }

  UCHAR prefix = p->Data[p->Offset];
  if (prefix == 0xFE) {
    *status = desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
    return FALSE;
  }

  static const UCHAR sizes[4] = {0, 1, 2, 4};
  ULONG size = sizes[prefix & 3];
  if (p->Offset + 1 + size > p->Length) {
    static const ULONG errors[5] = {0, 6, 7, 0, 8};
    *status = desc_fail(p, errors[size], STATUS_BUFFER_TOO_SMALL);
    return FALSE;
  }

  const UCHAR *d = p->Data + p->Offset + 1;
  item->Prefix = prefix;
  item->Size = size;
  item->Unsigned = 0;

  for (ULONG i = 0; i < size; i++) {
    item->Unsigned |= (ULONG)d[i] << (8 * i);
  }

  if (size == 1) {
    item->Signed = (CHAR)item->Unsigned;
  }
  else if (size == 2) {
    item->Signed = (SHORT)item->Unsigned;
  }
  else {
    item->Signed = (LONG)item->Unsigned;
  }

  p->Offset += 1 + size;
  return TRUE;
}

static NTSTATUS count_pass(DESC_PARSER *p, ULONG *tlcs)
{
  DESC_ITEM item;
  NTSTATUS status;
  LONG depth = 0;
  ULONG usages = 0;
  ULONG count = 0;
  DESC_TLC counts = {};

  p->Offset = 0;

  while (next_item(p, &item, &status)) {
    switch (item.Prefix & 0xFC) {
      case 0x08:
      case 0x18:
        usages++;
        break;

      case 0xA8:
        if (item.Unsigned == 1) {
          for (;;) {
            if (!next_item(p, &item, &status)) {
              if (NT_SUCCESS(status)) {
                return desc_fail(p, 32, STATUS_COULD_NOT_INTERPRET);
              }
              return status;
            }

            if ((item.Prefix & 0xFC) == 0xA8) {
              if (item.Unsigned != 0) {
                return desc_fail(p, 34, STATUS_COULD_NOT_INTERPRET);
              }
              break;
            }

            if ((item.Prefix & 0xFC) != 0x08) {
              return desc_fail(p, 33, STATUS_COULD_NOT_INTERPRET);
            }

            usages++;
          }
        }
        else {
          return desc_fail(p, 34, STATUS_COULD_NOT_INTERPRET);
        }
        break;

      case 0xA0:
        if (++depth == 1) {
          if (usages != 1) {
            return desc_fail(p, 11, STATUS_COULD_NOT_INTERPRET);
          }
          memset(&counts, 0, sizeof(counts));
          counts.Nodes = 1;
        }
        else {
          counts.Nodes += (USHORT)(usages ? usages : 1);
        }
        usages = 0;
        break;

      case 0xC0:
        if (--depth < 0) {
          return desc_fail(p, 4, STATUS_COULD_NOT_INTERPRET);
        }

        if (!depth) {
          ULONG total_caps = (ULONG)counts.Caps[0] + counts.Caps[1] +
                             counts.Caps[2];
          ULONG size = HEADER_SIZE + CAP_SIZE * total_caps +
                       NODE_SIZE * counts.Nodes + CAP_SIZE;
          if (size > 0xFFFF) {
            return desc_fail(p, 5, STATUS_COULD_NOT_INTERPRET);
          }

          if (p->Tlc) {
            p->Tlc[count] = counts;
            p->Tlc[count].Length = size;
          }

          count++;
        }

        usages = 0;
        break;

      case 0x80:
      case 0x90:
      case 0xB0: {
        if (!depth) {
          return desc_fail(p, 27, STATUS_COULD_NOT_INTERPRET);
        }

        if (item.Size == 0 || item.Size == 4) {
          return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
        }

        ULONG kind = (item.Prefix & 0xFC) == 0x80 ? T_INPUT
                   : (item.Prefix & 0xFC) == 0x90 ? T_OUTPUT
                                                  : T_FEATURE;
        if (usages) {
          counts.Caps[kind] += (USHORT)usages;
        }
        else if (!(item.Unsigned & 1u)) {
          return desc_fail(p, 10, STATUS_COULD_NOT_INTERPRET);
        }

        usages = 0;
        break;
      }

      case 0x84:
        if (!depth) {
          return desc_fail(p, 19, STATUS_COULD_NOT_INTERPRET);
        }

        p->UsesIds = TRUE;
        break;

      default:
        break;
    }
  }

  if (!NT_SUCCESS(status)) {
    return status;
  }

  if (depth) {
    return desc_fail(p, 4, STATUS_COULD_NOT_INTERPRET);
  }

  if (!count) {
    return desc_fail(p, 26, STATUS_NO_DATA_DETECTED);
  }

  *tlcs = count;
  return STATUS_SUCCESS;
}

static PUCHAR tlc_cap_at(DESC_TLC *t, ULONG index)
{
  return t->Blob + HEADER_SIZE + CAP_SIZE * index;
}

static PUCHAR tlc_node_at(DESC_TLC *t, ULONG index)
{
  ULONG caps = (ULONG)t->Caps[0] + t->Caps[1] + t->Caps[2];
  return t->Blob + HEADER_SIZE + CAP_SIZE * caps + NODE_SIZE * index;
}

static ULONG desc_usage_count(const DESC_USAGE *u)
{
  return u->Range ? (ULONG)u->Max - u->Min + 1u : 1u;
}

static void clear_locals(DESC_LOCALS *l)
{
  l->Count = 0;
  l->InSet = FALSE;
  l->SetStarted = FALSE;
  l->StringIndex = 0;
  l->StringMin = 0;
  l->StringMax = 0;
  l->StringRange = FALSE;
  l->DesignatorIndex = 0;
  l->DesignatorMin = 0;
  l->DesignatorMax = 0;
  l->DesignatorRange = FALSE;
}

static DESC_USAGE *push_usage(DESC_PARSER *p)
{
  DESC_LOCALS *l = p->Local;
  if (l->Count >= MAX_USAGES) {
    return nullptr;
  }

  DESC_USAGE *u = &l->Usage[l->Count++];
  memset(u, 0, sizeof(*u));
  if (l->InSet) {
    u->Alias = l->SetStarted;
    l->SetStarted = TRUE;
  }

  return u;
}

static USHORT page_of(DESC_PARSER *p, const DESC_USAGE *u)
{
  return u->HasPage ? u->Page : p->Global.UsagePage;
}

static NTSTATUS local_item(DESC_PARSER *p, const DESC_ITEM *item)
{
  DESC_LOCALS *l = p->Local;
  DESC_USAGE *top = l->Count ? &l->Usage[l->Count - 1] : nullptr;
  DESC_USAGE *u;

  switch (item->Prefix) {
    case 0x08:
    case 0x09:
    case 0x0A:
    case 0x0B:
      if (top && !top->Usage && !top->Min && !top->Max && !l->InSet) {
        u = top;
      }
      else if (!(u = push_usage(p))) {
        return desc_fail(p, 16, STATUS_INSUFFICIENT_RESOURCES);
      }

      u->Usage = (USHORT)item->Unsigned;
      u->HasUsage = TRUE;
      if (item->Size == 4) {
        u->Page = (USHORT)(item->Unsigned >> 16);
        u->HasPage = TRUE;
      }
      return STATUS_SUCCESS;

    case 0x18:
    case 0x19:
    case 0x1A:
    case 0x1B:
      if (top && !top->HasUsage && !top->HasMin) {
        u = top;
      }
      else if (!(u = push_usage(p))) {
        return desc_fail(p, 16, STATUS_INSUFFICIENT_RESOURCES);
      }

      u->Range = TRUE;
      u->Min = (USHORT)item->Unsigned;
      u->HasMin = TRUE;
      if (item->Size == 4) {
        u->Page = (USHORT)(item->Unsigned >> 16);
        u->HasPage = TRUE;
      }
      return STATUS_SUCCESS;

    case 0x28:
    case 0x29:
    case 0x2A:
    case 0x2B:
      if (top && !top->HasUsage && !top->HasMax) {
        u = top;
      }
      else if (!(u = push_usage(p))) {
        return desc_fail(p, 16, STATUS_INSUFFICIENT_RESOURCES);
      }

      u->Range = TRUE;
      u->Max = (USHORT)item->Unsigned;
      u->HasMax = TRUE;
      if (item->Size == 4) {
        u->Page = (USHORT)(item->Unsigned >> 16);
        u->HasPage = TRUE;
      }
      return STATUS_SUCCESS;

    case 0x38:
    case 0x39:
    case 0x3A:
      l->DesignatorIndex = (USHORT)item->Unsigned;
      l->DesignatorRange = FALSE;
      return STATUS_SUCCESS;

    case 0x48:
    case 0x49:
    case 0x4A:
      l->DesignatorMin = (USHORT)item->Unsigned;
      l->DesignatorRange = TRUE;
      return STATUS_SUCCESS;

    case 0x58:
    case 0x59:
    case 0x5A:
      l->DesignatorMax = (USHORT)item->Unsigned;
      l->DesignatorRange = TRUE;
      return STATUS_SUCCESS;

    case 0x78:
    case 0x79:
    case 0x7A:
      l->StringIndex = (USHORT)item->Unsigned;
      l->StringRange = FALSE;
      return STATUS_SUCCESS;

    case 0x88:
    case 0x89:
    case 0x8A:
      l->StringMin = (USHORT)item->Unsigned;
      l->StringRange = TRUE;
      return STATUS_SUCCESS;

    case 0x98:
    case 0x99:
    case 0x9A:
      l->StringMax = (USHORT)item->Unsigned;
      l->StringRange = TRUE;
      return STATUS_SUCCESS;

    case 0xA8:
    case 0xA9:
      l->InSet = (item->Unsigned == 1);
      l->SetStarted = FALSE;
      return STATUS_SUCCESS;

    default:
      return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
  }
}

static void add_token(DESC_GLOBALS *g, const DESC_ITEM *item)
{
  ULONG slot = g->Tokens < 4 ? g->Tokens++ : 3;
  g->Token[slot].Token = item->Prefix;
  if (item->Size) {
    g->Token[slot].Data = item->Unsigned;
  }
}

static NTSTATUS global_item(DESC_PARSER *p, const DESC_ITEM *item)
{
  DESC_GLOBALS *g = &p->Global;

  switch (item->Prefix) {
    case 0x04:
    case 0x05:
    case 0x06:
      g->UsagePage = (USHORT)item->Unsigned;
      return STATUS_SUCCESS;

    case 0x14:
    case 0x15:
    case 0x16:
    case 0x17:
      g->LogicalMin = item->Signed;
      return STATUS_SUCCESS;

    case 0x24:
    case 0x25:
    case 0x26:
    case 0x27:
      g->LogicalMax = item->Signed;
      return STATUS_SUCCESS;

    case 0x34:
    case 0x35:
    case 0x36:
    case 0x37:
      g->PhysicalMin = item->Signed;
      return STATUS_SUCCESS;

    case 0x44:
    case 0x45:
    case 0x46:
    case 0x47:
      g->PhysicalMax = item->Signed;
      return STATUS_SUCCESS;

    case 0x54:
    case 0x55:
    case 0x56:
    case 0x57:
      g->UnitExp = item->Signed;
      return STATUS_SUCCESS;

    case 0x64:
    case 0x65:
    case 0x66:
    case 0x67:
      g->Unit = item->Unsigned;
      return STATUS_SUCCESS;

    case 0x74:
    case 0x75:
    case 0x76:
      g->ReportSize = item->Unsigned;
      return STATUS_SUCCESS;

    case 0x94:
    case 0x95:
    case 0x96:
    case 0x97:
      g->ReportCount = item->Unsigned;
      return STATUS_SUCCESS;

    case 0xA4:
      if (p->StackDepth >= MAX_DEPTH) {
        return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
      }
      p->Stack[p->StackDepth++] = *g;
      return STATUS_SUCCESS;

    case 0xB4:
      if (!p->StackDepth) {
        return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
      }
      *g = p->Stack[--p->StackDepth];
      return STATUS_SUCCESS;

    default:
      add_token(g, item);
      return STATUS_SUCCESS;
  }
}

static DESC_REPORT *new_report(DESC_PARSER *p, UCHAR id, UCHAR collection)
{
  if (p->ReportCount == p->ReportCapacity) {
    ULONG capacity = p->ReportCapacity ? p->ReportCapacity * 2 : 8;
    DESC_REPORT *grown = desc_zalloc(
      p->PoolType, sizeof(DESC_REPORT) * capacity
    );
    if (!grown) {
      return nullptr;
    }

    if (p->Reports) {
      memcpy(grown, p->Reports, sizeof(DESC_REPORT) * p->ReportCount);
      ExFreePool(p->Reports);
    }

    p->Reports = grown;
    p->ReportCapacity = capacity;
  }

  DESC_REPORT *r = &p->Reports[p->ReportCount++];
  memset(r, 0, sizeof(*r));
  r->Id = id;
  r->Collection = collection;
  r->Bits[0] = 8;
  r->Bits[1] = 8;
  r->Bits[2] = 8;
  return r;
}

static NTSTATUS report_id_item(
  DESC_PARSER *p,
  const DESC_ITEM *item,
  ULONG tlc,
  ULONG first_report
)
{
  if (!item->Unsigned || item->Unsigned > 0xFF) {
    return desc_fail(p, 20, STATUS_COULD_NOT_INTERPRET);
  }

  UCHAR id = (UCHAR)item->Unsigned;
  for (ULONG i = 0; i < p->ReportCount; i++) {
    if (p->Reports[i].Claimed && p->Reports[i].Id == id) {
      if (p->Reports[i].Collection != tlc + 1) {
        return desc_fail(p, 19, STATUS_COULD_NOT_INTERPRET);
      }
      p->Global.Report = (LONG)i;
      return STATUS_SUCCESS;
    }
  }

  DESC_REPORT *first = &p->Reports[first_report];
  if (!first->Claimed) {
    first->Claimed = TRUE;
    first->Id = id;
    p->Global.Report = (LONG)first_report;
    return STATUS_SUCCESS;
  }

  DESC_REPORT *r = new_report(p, id, (UCHAR)(tlc + 1));
  if (!r) {
    return desc_fail(p, 3, STATUS_INSUFFICIENT_RESOURCES);
  }

  r->Claimed = TRUE;
  p->Global.Report = (LONG)(r - p->Reports);
  return STATUS_SUCCESS;
}

static void fill_cap(
  DESC_PARSER *p,
  DESC_TLC *t,
  PUCHAR cap,
  const DESC_USAGE *u,
  ULONG bits,
  ULONG count,
  ULONG start,
  ULONG data,
  ULONG flags,
  USHORT link
)
{
  DESC_LOCALS *l = p->Local;
  DESC_GLOBALS *g = &p->Global;
  USHORT page = page_of(p, u);

  put16(cap + 0, page);
  cap[2] = p->Reports[g->Report].Claimed ? p->Reports[g->Report].Id : 0;
  cap[3] = (UCHAR)(start % 8);
  put16(cap + 4, bits);
  put16(cap + 6, count);
  put16(cap + 8, start / 8);
  put16(cap + 10, bits * count);
  put32(cap + 12, data);
  put16(cap + 16, start / 8 + (start % 8 + bits * count + 7) / 8);

  PUCHAR node = tlc_node_at(t, link);
  put16(cap + 18, link);
  put16(cap + 20, get16(node + 2));
  put16(cap + 22, get16(node + 0));

  if (l->StringRange) {
    flags |= CAP_STRING_RANGE;
  }

  if (l->DesignatorRange) {
    flags |= CAP_DESIGNATOR_RANGE;
  }

  flags |= g->Tokens << 28;
  put32(cap + 24, flags);

  for (ULONG i = 0; i < g->Tokens; i++) {
    cap[28 + 8 * i] = g->Token[i].Token;
    put32(cap + 32 + 8 * i, g->Token[i].Data);
  }

  USHORT umin = u->Range ? u->Min : u->Usage;
  USHORT umax = u->Range ? u->Max : u->Usage;
  put16(cap + 60, umin);
  put16(cap + 62, umax);
  put16(cap + 64, l->StringRange ? l->StringMin : l->StringIndex);
  put16(cap + 66, l->StringRange ? l->StringMax : l->StringIndex);
  put16(cap + 68, l->DesignatorRange ? l->DesignatorMin : l->DesignatorIndex);
  put16(cap + 70, l->DesignatorRange ? l->DesignatorMax : l->DesignatorIndex);
  put32(cap + 96, g->Unit);
  put32(cap + 100, (ULONG)g->UnitExp);

  if (page == HID_USAGE_PAGE_GENERIC &&
      umin <= HID_USAGE_GENERIC_SYSCTL_WAKE &&
      umax >= HID_USAGE_GENERIC_SYSCTL_POWER) {
    ULONG power = 0;
    if (umin <= HID_USAGE_GENERIC_SYSCTL_POWER &&
        umax >= HID_USAGE_GENERIC_SYSCTL_POWER) {
      power |= SYS_BUTTON_POWER;
    }
    if (umin <= HID_USAGE_GENERIC_SYSCTL_SLEEP &&
        umax >= HID_USAGE_GENERIC_SYSCTL_SLEEP) {
      power |= SYS_BUTTON_SLEEP;
    }
    if (umin <= HID_USAGE_GENERIC_SYSCTL_WAKE &&
        umax >= HID_USAGE_GENERIC_SYSCTL_WAKE) {
      power |= SYS_BUTTON_WAKE;
    }
    put32(t->Blob + 12, get32(t->Blob + 12) | power);
  }
}

static NTSTATUS main_item(
  DESC_PARSER *p,
  const DESC_ITEM *item,
  ULONG type,
  DESC_TLC *t,
  USHORT link
)
{
  DESC_LOCALS *l = p->Local;
  DESC_GLOBALS *g = &p->Global;

  if (g->Report < 0) {
    return desc_fail(p, 22, STATUS_COULD_NOT_INTERPRET);
  }

  DESC_REPORT *r = &p->Reports[g->Report];
  if (p->UsesIds && !r->Claimed) {
    return desc_fail(p, 22, STATUS_COULD_NOT_INTERPRET);
  }

  ULONG data = item->Unsigned & (item->Size == 1 ? 0xFFu : 0xFFFFu);
  BOOLEAN constant = (data & 1u) != 0;
  BOOLEAN variable = (data & 2u) != 0;
  ULONG size = g->ReportSize;
  ULONG count = g->ReportCount;
  ULONG start = r->Bits[type];
  r->Bits[type] = (r->Bits[type] + size * count) & 0xFFFFu;

  ULONG first = (type == T_INPUT) ? 0u
              : (type == T_OUTPUT) ? t->Caps[0]
                                   : (ULONG)t->Caps[0] + t->Caps[1];
  ULONG limit = first + t->Caps[type];
  ULONG flags = (data & 4u) ? 0u : CAP_ABSOLUTE;

  if (!variable) {
    if (constant) {
      return STATUS_SUCCESS;
    }

    if (l->Count && l->Usage[l->Count - 1].Alias) {
      return desc_fail(p, 64, STATUS_COULD_NOT_INTERPRET);
    }

    PUCHAR last = nullptr;
    for (LONG i = (LONG)l->Count - 1; i >= 0; i--) {
      DESC_USAGE *u = &l->Usage[i];
      if (u->Range && u->Max < u->Min) {
        return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
      }

      if (t->Last[type] >= limit) {
        return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
      }

      last = tlc_cap_at(t, t->Last[type]++);
      ULONG cf = flags | CAP_ARRAY_MORE | CAP_BUTTON |
                 (u->Range ? CAP_RANGE : 0u);
      fill_cap(p, t, last, u, size, count, start, data, cf, link);
      put32(last + 76, (ULONG)g->LogicalMin);
      put32(last + 80, (ULONG)g->LogicalMax);
    }

    if (last) {
      put32(last + 24, get32(last + 24) & ~CAP_ARRAY_MORE);
    }

    clear_locals(l);
    return STATUS_SUCCESS;
  }

  DESC_USAGE *top = l->Count ? &l->Usage[l->Count - 1] : nullptr;
  if (!top || (!top->Usage && !top->Min && !top->Max && !top->Range)) {
    if (constant) {
      l->Count = 0;
      return STATUS_SUCCESS;
    }

    if (!top) {
      return desc_fail(p, 10, STATUS_COULD_NOT_INTERPRET);
    }
  }

  if (top->Range && top->Max < top->Min) {
    return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
  }

  if (!count) {
    return STATUS_SUCCESS;
  }

  ULONG total = 0;
  for (ULONG i = 0; i < l->Count; i++) {
    if (!l->Usage[i].Alias) {
      total += desc_usage_count(&l->Usage[i]);
    }
  }

  while (total > count && l->Count) {
    DESC_USAGE *u = &l->Usage[l->Count - 1];
    if (u->Alias) {
      l->Count--;
      continue;
    }

    ULONG n = desc_usage_count(u);
    if (n > total - count) {
      u->Max = (USHORT)(u->Max - (total - count));
      total = count;
    }
    else {
      l->Count--;
      total -= n;
    }
  }

  ULONG field[MAX_USAGES];
  ULONG fields[MAX_USAGES];
  ULONG at = 0;
  ULONG last_primary = 0;

  for (ULONG i = 0; i < l->Count; i++) {
    if (l->Usage[i].Alias) {
      field[i] = field[last_primary];
      fields[i] = fields[last_primary];
      continue;
    }

    field[i] = at;
    fields[i] = desc_usage_count(&l->Usage[i]);
    at += fields[i];
    last_primary = i;
  }

  ULONG extra = count > total ? count - total : 0;
  for (LONG i = (LONG)l->Count - 1; i >= 0 && extra; i--) {
    if (i == (LONG)last_primary ||
        (l->Usage[i].Alias && field[i] == field[last_primary])) {
      fields[i] += extra;
    }
  }

  BOOLEAN first_cap = TRUE;
  for (LONG i = (LONG)l->Count - 1; i >= 0; i--) {
    DESC_USAGE *u = &l->Usage[i];
    if (t->Last[type] >= limit) {
      return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
    }

    PUCHAR cap = tlc_cap_at(t, t->Last[type]++);
    ULONG cf = flags | (u->Range ? CAP_RANGE : 0u) |
               (u->Alias ? CAP_ALIAS : 0u);
    if (size == 1) {
      cf |= CAP_BUTTON;
    }
    if (constant && first_cap) {
      cf |= CAP_CONSTANT;
    }
    first_cap = FALSE;

    fill_cap(
      p, t, cap, u, size, fields[i], start + size * field[i], data, cf, link
    );

    if (size != 1) {
      cap[76] = (data & 0x40u) != 0;
      put32(cap + 80, (ULONG)g->LogicalMin);
      put32(cap + 84, (ULONG)g->LogicalMax);
      put32(cap + 88, (ULONG)g->PhysicalMin);
      put32(cap + 92, (ULONG)g->PhysicalMax);
    }
  }

  clear_locals(l);
  return STATUS_SUCCESS;
}

static void assign_indices(DESC_TLC *t)
{
  ULONG first = 0;

  for (ULONG type = 0; type < 3; type++) {
    ULONG next = 0;
    for (ULONG i = first; i < t->Last[type];) {
      ULONG end = i;
      while (end + 1 < t->Last[type] &&
             (get32(tlc_cap_at(t, end) + 24) & CAP_ARRAY_MORE)) {
        end++;
      }

      for (LONG c = (LONG)end; c >= (LONG)i; c--) {
        PUCHAR cap = tlc_cap_at(t, (ULONG)c);
        ULONG span = get16(cap + 62) - get16(cap + 60);
        put16(cap + 72, next);
        put16(cap + 74, next + span);
        next += span + 1;
      }

      i = end + 1;
    }

    first += t->Caps[type];
  }
}

static NTSTATUS close_tlc(DESC_PARSER *p, DESC_TLC *t, ULONG tlc)
{
  ULONG longest[3] = {};

  for (ULONG i = 0; i < p->ReportCount; i++) {
    DESC_REPORT *r = &p->Reports[i];
    if (r->Collection != tlc + 1) {
      continue;
    }

    for (ULONG type = 0; type < 3; type++) {
      if (r->Bits[type] % 8) {
        return desc_fail(p, 9, STATUS_COULD_NOT_INTERPRET);
      }

      if (r->Bits[type] / 8 > longest[type]) {
        longest[type] = r->Bits[type] / 8;
      }
    }
  }

  ULONG first = 0;
  for (ULONG type = 0; type < 3; type++) {
    PUCHAR info = t->Blob + 16 + 8 * type;
    put16(info + 0, first);
    put16(info + 2, t->Caps[type]);
    put16(info + 4, t->Last[type]);
    put16(info + 6, longest[type] == 1 ? 0 : longest[type]);
    first += t->Caps[type];
  }

  put16(t->Blob + 40, CAP_SIZE * first);
  put16(t->Blob + 42, t->NodesUsed);
  assign_indices(t);
  return STATUS_SUCCESS;
}

static NTSTATUS fill_pass(DESC_PARSER *p)
{
  DESC_ITEM item;
  NTSTATUS status;
  LONG depth = 0;
  LONG tlc = -1;
  ULONG first_report = 0;
  USHORT stack[MAX_DEPTH];
  DESC_LOCALS *l = p->Local;
  DESC_TLC *t = nullptr;

  p->Offset = 0;
  p->Global.Report = -1;

  while (next_item(p, &item, &status)) {
    ULONG type = (item.Prefix >> 2) & 3u;
    if (type == 1) {
      if ((item.Prefix & 0xFC) == 0x84 && depth > 0) {
        status = report_id_item(p, &item, (ULONG)tlc, first_report);
        if (!NT_SUCCESS(status)) {
          return status;
        }
        continue;
      }

      if ((item.Prefix & 0xFC) == 0x84) {
        return desc_fail(p, 19, STATUS_COULD_NOT_INTERPRET);
      }

      status = global_item(p, &item);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      continue;
    }

    if (type == 2) {
      status = local_item(p, &item);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      continue;
    }

    if (type == 3) {
      return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
    }

    switch (item.Prefix & 0xFC) {
      case 0xA0: {
        DESC_USAGE *u = l->Count ? &l->Usage[l->Count - 1] : nullptr;
        USHORT page = u ? page_of(p, u) : p->Global.UsagePage;
        USHORT usage = u ? (u->Range ? u->Min : u->Usage) : 0;

        if (depth == 0) {
          if (tlc >= 0 && p->UsesIds && !p->Reports[first_report].Claimed) {
            return desc_fail(p, 21, STATUS_COULD_NOT_INTERPRET);
          }

          t = &p->Tlc[++tlc];
          DESC_REPORT *r = new_report(p, 0, (UCHAR)(tlc + 1));
          if (!r) {
            return desc_fail(p, 3, STATUS_INSUFFICIENT_RESOURCES);
          }

          first_report = p->ReportCount - 1;
          p->Global.Report = (LONG)first_report;
          memcpy(t->Blob, "HidP KDR", 8);
          put16(t->Blob + 8, usage);
          put16(t->Blob + 10, page);

          ULONG at = 0;
          for (ULONG k = 0; k < 3; k++) {
            t->Last[k] = (USHORT)at;
            at += t->Caps[k];
          }

          PUCHAR node = tlc_node_at(t, 0);
          put16(node + 0, usage);
          put16(node + 2, page);
          put32(node + 12, item.Unsigned & 0xFFu);
          t->NodesUsed = 1;
          stack[0] = 0;
        }
        else {
          if (depth >= (LONG)MAX_DEPTH || t->NodesUsed >= t->Nodes) {
            return desc_fail(p, 3, STATUS_COULD_NOT_INTERPRET);
          }

          USHORT parent = stack[depth - 1];
          USHORT index = t->NodesUsed++;
          PUCHAR node = tlc_node_at(t, index);
          PUCHAR up = tlc_node_at(t, parent);
          put16(node + 0, usage);
          put16(node + 2, page);
          put16(node + 4, parent);
          put16(node + 8, get16(up + 10));
          put32(
            node + 12,
            (item.Unsigned & 0xFFu) | (u && u->Alias ? 0x100u : 0u)
          );
          put16(up + 10, index);
          put16(up + 6, get16(up + 6) + 1);
          stack[depth] = index;
        }

        depth++;
        clear_locals(l);
        break;
      }

      case 0xC0:
        if (--depth < 0) {
          return desc_fail(p, 4, STATUS_COULD_NOT_INTERPRET);
        }

        if (!depth) {
          status = close_tlc(p, t, (ULONG)tlc);
          if (!NT_SUCCESS(status)) {
            return status;
          }
        }

        clear_locals(l);
        break;

      case 0x80:
      case 0x90:
      case 0xB0: {
        if (item.Prefix == 0x83 || item.Prefix == 0x93 ||
            item.Prefix == 0xB3 || !item.Size) {
          return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
        }

        ULONG kind = (item.Prefix & 0xFC) == 0x80 ? T_INPUT
                   : (item.Prefix & 0xFC) == 0x90 ? T_OUTPUT
                                                  : T_FEATURE;
        status = main_item(p, &item, kind, t, stack[depth - 1]);
        if (!NT_SUCCESS(status)) {
          return status;
        }
        break;
      }

      default:
        return desc_fail(p, 18, STATUS_COULD_NOT_INTERPRET);
    }
  }

  return status;
}

void NTAPI HidP_FreeCollectionDescription(PHIDP_DEVICE_DESC desc)
{
  if (!desc) {
    return;
  }

  if (desc->CollectionDesc) {
    for (ULONG i = 0; i < desc->CollectionDescLength; i++) {
      if (desc->CollectionDesc[i].PreparsedData) {
        ExFreePool(desc->CollectionDesc[i].PreparsedData);
      }
    }

    ExFreePool(desc->CollectionDesc);
  }

  if (desc->ReportIDs) {
    ExFreePool(desc->ReportIDs);
  }
}

static NTSTATUS get_collection_description_impl(
  PHIDP_REPORT_DESCRIPTOR report_desc,
  ULONG desc_length,
  POOL_TYPE pool_type,
  PHIDP_DEVICE_DESC out
)
{
  if (!out) {
    return STATUS_INVALID_PARAMETER;
  }

  memset(out, 0, sizeof(*out));
  if (!report_desc || !desc_length) {
    return STATUS_NO_DATA_DETECTED;
  }

  DESC_PARSER *p = desc_zalloc(pool_type, sizeof(*p));
  if (!p) {
    out->Dbg.BreakOffset = desc_length;
    out->Dbg.ErrorCode = 1;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  p->Data = report_desc;
  p->Length = desc_length;
  p->PoolType = pool_type;

  ULONG tlcs = 0;
  NTSTATUS status = count_pass(p, &tlcs);

  if (NT_SUCCESS(status)) {
    p->Tlc = desc_zalloc(pool_type, sizeof(DESC_TLC) * tlcs);
    p->Local = desc_zalloc(pool_type, sizeof(DESC_LOCALS));
    if (!p->Tlc || !p->Local) {
      status = desc_fail(p, 3, STATUS_INSUFFICIENT_RESOURCES);
    }
  }

  if (NT_SUCCESS(status)) {
    status = count_pass(p, &tlcs);
  }

  for (ULONG i = 0; NT_SUCCESS(status) && i < tlcs; i++) {
    p->Tlc[i].Blob = desc_zalloc(pool_type, p->Tlc[i].Length);
    if (!p->Tlc[i].Blob) {
      status = desc_fail(p, 3, STATUS_INSUFFICIENT_RESOURCES);
    }
  }

  if (NT_SUCCESS(status)) {
    status = fill_pass(p);
  }

  if (NT_SUCCESS(status)) {
    out->CollectionDesc = desc_zalloc(
      pool_type, sizeof(HIDP_COLLECTION_DESC) * tlcs
    );
    out->ReportIDs = desc_zalloc(
      pool_type, sizeof(HIDP_REPORT_IDS) * p->ReportCount
    );
    if (!out->CollectionDesc || !out->ReportIDs) {
      status = desc_fail(p, 1, STATUS_INSUFFICIENT_RESOURCES);
    }
  }

  if (NT_SUCCESS(status)) {
    out->CollectionDescLength = tlcs;
    for (ULONG i = 0; i < tlcs; i++) {
      DESC_TLC *t = &p->Tlc[i];
      HIDP_COLLECTION_DESC *c = &out->CollectionDesc[i];
      c->UsagePage = get16(t->Blob + 10);
      c->Usage = get16(t->Blob + 8);
      c->CollectionNumber = (UCHAR)(i + 1);
      c->InputLength = get16(t->Blob + 16 + 6);
      c->OutputLength = get16(t->Blob + 24 + 6);
      c->FeatureLength = get16(t->Blob + 32 + 6);
      c->PreparsedDataLength = (USHORT)t->Length;
      c->PreparsedData = (PHIDP_PREPARSED_DATA)t->Blob;
      t->Blob = nullptr;
    }

    out->ReportIDsLength = p->ReportCount;
    for (ULONG i = 0; i < p->ReportCount; i++) {
      DESC_REPORT *r = &p->Reports[i];
      HIDP_REPORT_IDS *o = &out->ReportIDs[i];
      o->ReportID = r->Claimed ? r->Id : 0;
      o->CollectionNumber = r->Collection;

      USHORT *lengths[3] = {
        &o->InputLength,
        &o->OutputLength,
        &o->FeatureLength,
      };
      for (ULONG type = 0; type < 3; type++) {
        ULONG bytes = r->Bits[type] / 8;
        *lengths[type] = (USHORT)(
          o->ReportID ? (bytes == 1 ? 0 : bytes) : bytes - 1
        );
      }
    }
  }
  else {
    HidP_FreeCollectionDescription(out);
    out->CollectionDesc = nullptr;
    out->CollectionDescLength = 0;
    out->ReportIDs = nullptr;
    out->ReportIDsLength = 0;
  }

  out->Dbg.BreakOffset = p->Offset;
  out->Dbg.ErrorCode = p->Error;

  if (p->Tlc) {
    for (ULONG i = 0; i < tlcs; i++) {
      if (p->Tlc[i].Blob) {
        ExFreePool(p->Tlc[i].Blob);
      }
    }
    ExFreePool(p->Tlc);
  }

  if (p->Local) {
    ExFreePool(p->Local);
  }

  if (p->Reports) {
    ExFreePool(p->Reports);
  }

  ExFreePool(p);
  return status;
}

NTSTATUS NTAPI HidP_GetCollectionDescription(
  PHIDP_REPORT_DESCRIPTOR report_desc,
  ULONG desc_length,
  POOL_TYPE pool_type,
  PHIDP_DEVICE_DESC device_description
)
{
  return get_collection_description_impl(
    report_desc, desc_length, pool_type, device_description
  );
}

NTSTATUS NTAPI HidP_GetCollectionDescription2(
  PHIDP_REPORT_DESCRIPTOR report_desc,
  ULONG desc_length,
  POOL_TYPE pool_type,
  PHIDP_DEVICE_DESC device_description
)
{
  return get_collection_description_impl(
    report_desc, desc_length, pool_type, device_description
  );
}

NTSTATUS NTAPI HidP_GetCaps(PHIDP_PREPARSED_DATA data, PHIDP_CAPS caps)
{
  BLOB b = (BLOB)data;
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  memset(caps, 0, sizeof(*caps));
  caps->Usage = get16(b + 8);
  caps->UsagePage = get16(b + 10);
  caps->NumberLinkCollectionNodes = get16(b + 42);

  USHORT *lengths[3] = {
    &caps->InputReportByteLength,
    &caps->OutputReportByteLength,
    &caps->FeatureReportByteLength,
  };
  USHORT *counts[3][3] = {
    {
      &caps->NumberInputButtonCaps,
      &caps->NumberInputValueCaps,
      &caps->NumberInputDataIndices,
    },
    {
      &caps->NumberOutputButtonCaps,
      &caps->NumberOutputValueCaps,
      &caps->NumberOutputDataIndices,
    },
    {
      &caps->NumberFeatureButtonCaps,
      &caps->NumberFeatureValueCaps,
      &caps->NumberFeatureDataIndices,
    },
  };

  for (ULONG type = 0; type < 3; type++) {
    KIND k;
    kind_of(b, (HIDP_REPORT_TYPE)type, &k);
    *lengths[type] = k.Length;

    for (ULONG i = k.First; i < k.Last; i++) {
      CAP c = cap_read(b, i);
      (*counts[type][(c.Flags & CAP_BUTTON) ? 0 : 1])++;
      *counts[type][2] += (USHORT)(c.DataMax - c.DataMin + 1);
    }
  }

  return HIDP_STATUS_SUCCESS;
}

static NTSTATUS query_caps(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  BOOLEAN buttons,
  PVOID out,
  PUSHORT length,
  BLOB b
)
{
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  KIND k;
  if (!kind_of(b, type, &k)) {
    return HIDP_STATUS_INVALID_REPORT_TYPE;
  }

  ULONG count = 0;
  BOOLEAN short_list = FALSE;

  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if (!(c.Flags & CAP_BUTTON) != !buttons) {
      continue;
    }

    if ((page && c.Page != page) || !link_matches(link, c.Link) ||
        (usage && !usage_matches(&c, usage))) {
      continue;
    }

    if (count < *length) {
      USHORT reports = (c.Flags & CAP_RANGE) ? 1 : c.ReportCount;
      if (buttons) {
        HIDP_BUTTON_CAPS *o = (HIDP_BUTTON_CAPS *)out + count;
        memset(o, 0, sizeof(*o));
        o->UsagePage = c.Page;
        o->ReportID = c.ReportId;
        o->IsAlias = (c.Flags & CAP_ALIAS) != 0;
        o->BitField = (USHORT)c.BitField;
        o->LinkCollection = c.Link;
        o->LinkUsage = c.LinkUsage;
        o->LinkUsagePage = c.LinkPage;
        o->IsRange = (c.Flags & CAP_RANGE) != 0;
        o->IsStringRange = (c.Flags & CAP_STRING_RANGE) != 0;
        o->IsDesignatorRange = (c.Flags & CAP_DESIGNATOR_RANGE) != 0;
        o->IsAbsolute = (c.Flags & CAP_ABSOLUTE) != 0;
        o->ReportCount = reports;
        memcpy(&o->Range, c.Raw + 60, 16);
      }
      else {
        HIDP_VALUE_CAPS *o = (HIDP_VALUE_CAPS *)out + count;
        memset(o, 0, sizeof(*o));
        o->UsagePage = c.Page;
        o->LinkCollection = c.Link;
        o->LinkUsagePage = c.LinkPage;
        o->LinkUsage = c.LinkUsage;
        o->IsRange = (c.Flags & CAP_RANGE) != 0;
        o->IsStringRange = (c.Flags & CAP_STRING_RANGE) != 0;
        o->IsDesignatorRange = (c.Flags & CAP_DESIGNATOR_RANGE) != 0;
        o->ReportID = c.ReportId;
        o->BitField = (USHORT)c.BitField;
        o->BitSize = c.BitSize;
        o->IsAbsolute = (c.Flags & CAP_ABSOLUTE) != 0;
        o->HasNull = c.HasNull;
        o->Units = c.Units;
        o->UnitsExp = c.UnitsExp;
        o->LogicalMin = c.LogicalMin;
        o->LogicalMax = c.LogicalMax;
        o->PhysicalMin = c.PhysicalMin;
        o->PhysicalMax = c.PhysicalMax;
        o->IsAlias = (c.Flags & CAP_ALIAS) != 0;
        o->ReportCount = reports;
        memcpy(&o->Range, c.Raw + 60, 16);
      }
    }
    else {
      short_list = TRUE;
    }

    count++;
  }

  *length = (USHORT)count;
  if (!count) {
    return HIDP_STATUS_USAGE_NOT_FOUND;
  }

  return short_list ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetSpecificButtonCaps(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PHIDP_BUTTON_CAPS caps,
  PUSHORT length,
  PHIDP_PREPARSED_DATA data
)
{
  return query_caps(type, page, link, usage, TRUE, caps, length, (BLOB)data);
}

NTSTATUS NTAPI HidP_GetButtonCaps(
  HIDP_REPORT_TYPE type,
  PHIDP_BUTTON_CAPS caps,
  PUSHORT length,
  PHIDP_PREPARSED_DATA data
)
{
  return query_caps(type, 0, 0, 0, TRUE, caps, length, (BLOB)data);
}

NTSTATUS NTAPI HidP_GetSpecificValueCaps(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PHIDP_VALUE_CAPS caps,
  PUSHORT length,
  PHIDP_PREPARSED_DATA data
)
{
  return query_caps(type, page, link, usage, FALSE, caps, length, (BLOB)data);
}

NTSTATUS NTAPI HidP_GetValueCaps(
  HIDP_REPORT_TYPE type,
  PHIDP_VALUE_CAPS caps,
  PUSHORT length,
  PHIDP_PREPARSED_DATA data
)
{
  return query_caps(type, 0, 0, 0, FALSE, caps, length, (BLOB)data);
}

NTSTATUS NTAPI HidP_GetLinkCollectionNodes(
  PHIDP_LINK_COLLECTION_NODE nodes,
  PULONG length,
  PHIDP_PREPARSED_DATA data
)
{
  BLOB b = (BLOB)data;
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  ULONG count = get16(b + 42);
  ULONG room = *length;
  const UCHAR *first = b + HEADER_SIZE + get16(b + 40);
  *length = count;

  for (ULONG i = 0; i < count && i < room; i++) {
    const UCHAR *n = first + NODE_SIZE * i;
    HIDP_LINK_COLLECTION_NODE *o = &nodes[i];
    memset(o, 0, sizeof(*o));
    o->LinkUsage = get16(n);
    o->LinkUsagePage = get16(n + 2);
    o->Parent = get16(n + 4);
    o->NumberOfChildren = get16(n + 6);
    o->NextSibling = get16(n + 8);
    o->FirstChild = get16(n + 10);
    ULONG bits = get32(n + 12);
    o->CollectionType = bits & 0xFFu;
    o->IsAlias = (bits >> 8) & 1u;
  }

  return room >= count ? HIDP_STATUS_SUCCESS : HIDP_STATUS_BUFFER_TOO_SMALL;
}

ULONG NTAPI HidP_MaxUsageListLength(
  HIDP_REPORT_TYPE type,
  USAGE page,
  PHIDP_PREPARSED_DATA data
)
{
  BLOB b = (BLOB)data;
  KIND k;
  if (!loosely_signed(b) || !kind_of(b, type, &k)) {
    return 0;
  }

  ULONG total = 0;
  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if ((c.Flags & CAP_BUTTON) && (!page || c.Page == page)) {
      total += c.ReportCount;
    }
  }

  return total;
}

ULONG NTAPI HidP_MaxDataListLength(
  HIDP_REPORT_TYPE type,
  PHIDP_PREPARSED_DATA data
)
{
  BLOB b = (BLOB)data;
  KIND k;
  if (!loosely_signed(b) || !kind_of(b, type, &k)) {
    return 0;
  }

  ULONG total = 0;
  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    total += (c.Flags & (CAP_BUTTON | CAP_RANGE)) ? c.ReportCount : 1u;
  }

  return total;
}

static NTSTATUS get_usages_impl(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  PVOID list,
  BOOLEAN pages,
  PULONG length,
  BLOB b,
  const UCHAR *report,
  ULONG report_length
)
{
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  memset(list, 0, (*length) * sizeof(USAGE));

  KIND k;
  NTSTATUS status = begin_report(b, type, report_length, &k);
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  ULONG count = 0;
  BOOLEAN matched = FALSE;
  BOOLEAN wrong_id = FALSE;

  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if (!(c.Flags & CAP_BUTTON) || (page && c.Page != page) ||
        !link_matches(link, c.Link)) {
      continue;
    }

    if (!id_matches(&c, report)) {
      wrong_id = TRUE;
      continue;
    }

    matched = TRUE;
    ULONG offset = field_offset(&c);

    if (c.BitSize == 1) {
      for (ULONG bit = 0; bit < c.BitCount; bit++) {
        if ((offset + bit) / 8 >= report_length) {
          break;
        }

        if (!read_bits(report, report_length, offset + bit, 1)) {
          continue;
        }

        USAGE usage = (c.Flags & CAP_RANGE) ? (USAGE)(c.UsageMin + bit)
                                            : c.UsageMin;
        if (count < *length) {
          if (pages) {
            ((USAGE_AND_PAGE *)list)[count] = (USAGE_AND_PAGE){usage, c.Page};
          }
          else {
            ((PUSAGE)list)[count] = usage;
          }
        }

        count++;
      }

      continue;
    }

    ULONG last = run_end(b, &k, i);
    for (ULONG slot = 0; slot < c.ReportCount; slot++) {
      ULONG bit_at = offset + slot * c.BitSize;
      if (!bit_range_in_bounds(bit_at, c.BitSize, report_length)) {
        break;
      }

      ULONG value = read_bits(report, report_length, bit_at, c.BitSize);
      CAP owner;
      USAGE usage;
      if (!value || !array_usage(b, i, last, value, &owner, &usage) || !usage) {
        continue;
      }

      if (count < *length) {
        if (pages) {
          ((USAGE_AND_PAGE *)list)[count] = (USAGE_AND_PAGE){usage, owner.Page};
        }
        else {
          ((PUSAGE)list)[count] = usage;
        }
      }

      count++;
    }

    i = last;
  }

  ULONG room = *length;
  *length = count;
  if (!matched) {
    return wrong_id ? HIDP_STATUS_INCOMPATIBLE_REPORT_ID
                    : HIDP_STATUS_USAGE_NOT_FOUND;
  }

  return room < count ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetUsages(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  PUSAGE list,
  PULONG length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return get_usages_impl(
    type,
    page,
    link,
    list,
    page == 0,
    length,
    (BLOB)data,
    (const UCHAR *)report,
    report_length
  );
}

NTSTATUS NTAPI HidP_GetUsages2(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  PUSAGE list,
  PULONG length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return get_usages_impl(
    type,
    page,
    link,
    list,
    page == 0,
    length,
    (BLOB)data,
    (const UCHAR *)report,
    report_length
  );
}

NTSTATUS NTAPI HidP_GetUsagesEx(
  HIDP_REPORT_TYPE type,
  USHORT link,
  PUSAGE_AND_PAGE list,
  PULONG length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return get_usages_impl(
    type,
    0,
    link,
    list,
    TRUE,
    length,
    (BLOB)data,
    (const UCHAR *)report,
    report_length
  );
}

static NTSTATUS set_usage_one(
  BLOB b,
  const KIND *k,
  USAGE page,
  USHORT link,
  USAGE usage,
  BOOLEAN set,
  PUCHAR report,
  ULONG report_length
)
{
  if (!report_length) {
    return HIDP_STATUS_INVALID_REPORT_LENGTH;
  }

  BOOLEAN wrong_id = FALSE;
  BOOLEAN not_pressed = FALSE;
  BOOLEAN full = FALSE;

  for (ULONG i = k->First; i < k->Last; i++) {
    CAP c = cap_read(b, i);
    if (!(c.Flags & CAP_BUTTON) || c.Page != page ||
        !link_matches(link, c.Link)) {
      continue;
    }

    ULONG last = c.BitSize == 1 ? i : run_end(b, k, i);
    if (c.BitSize == 1) {
      if (!usage_matches(&c, usage)) {
        continue;
      }
    }
    else if (!array_index(b, i, last, usage)) {
      i = last;
      continue;
    }

    if (!id_matches(&c, report)) {
      wrong_id = TRUE;
      i = last;
      continue;
    }

    report[0] = c.ReportId;
    ULONG offset = field_offset(&c);

    if (c.BitSize == 1) {
      ULONG bit = offset + ((c.Flags & CAP_RANGE) ? (usage - c.UsageMin) : 0u);
      if (bit / 8 >= report_length) {
        return HIDP_STATUS_INVALID_REPORT_LENGTH;
      }

      UCHAR mask = (UCHAR)(1u << (bit % 8));
      if (set) {
        report[bit / 8] |= mask;
        return HIDP_STATUS_SUCCESS;
      }

      if (!(report[bit / 8] & mask)) {
        return HIDP_STATUS_BUTTON_NOT_PRESSED;
      }

      report[bit / 8] &= (UCHAR)~mask;
      return HIDP_STATUS_SUCCESS;
    }

    ULONG index = array_index(b, i, last, usage);
    if (!index) {
      return HIDP_STATUS_INTERNAL_ERROR;
    }

    for (ULONG slot = 0; slot < c.ReportCount; slot++) {
      ULONG at = offset + slot * c.BitSize;
      ULONG value = read_bits(report, report_length, at, c.BitSize);
      if (set && !value) {
        write_bits(report, report_length, at, c.BitSize, index);
        return HIDP_STATUS_SUCCESS;
      }

      if (!set && value == index) {
        for (ULONG next = slot + 1; next < c.ReportCount; next++) {
          ULONG next_val = read_bits(
            report, report_length, offset + next * c.BitSize, c.BitSize
          );
          write_bits(
            report,
            report_length,
            offset + (next - 1) * c.BitSize,
            c.BitSize,
            next_val
          );
        }

        write_bits(
          report,
          report_length,
          offset + (c.ReportCount - 1) * c.BitSize,
          c.BitSize,
          0
        );
        return HIDP_STATUS_SUCCESS;
      }
    }

    if (set) {
      full = TRUE;
    }
    else {
      not_pressed = TRUE;
    }

    i = last;
  }

  if (wrong_id) {
    return HIDP_STATUS_INCOMPATIBLE_REPORT_ID;
  }

  if (not_pressed) {
    return HIDP_STATUS_BUTTON_NOT_PRESSED;
  }

  if (full) {
    return HIDP_STATUS_BUFFER_TOO_SMALL;
  }

  return HIDP_STATUS_USAGE_NOT_FOUND;
}

static NTSTATUS set_usages_impl(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  PUSAGE list,
  PULONG length,
  BLOB b,
  PUCHAR report,
  ULONG report_length,
  BOOLEAN set
)
{
  KIND k;
  NTSTATUS status = begin_report(b, type, report_length, &k);
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  for (ULONG i = 0; i < *length; i++) {
    if (!list[i]) {
      continue;
    }

    status = set_usage_one(
      b, &k, page, link, list[i], set, report, report_length
    );
    if (status != HIDP_STATUS_SUCCESS) {
      *length = i;
      return status;
    }
  }

  return status;
}

NTSTATUS NTAPI HidP_SetUsages(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  PUSAGE list,
  PULONG length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return set_usages_impl(
    type, page, link, list, length, (BLOB)data, (PUCHAR)report, report_length,
    TRUE
  );
}

NTSTATUS NTAPI HidP_UnsetUsages(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  PUSAGE list,
  PULONG length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return set_usages_impl(
    type, page, link, list, length, (BLOB)data, (PUCHAR)report, report_length,
    FALSE
  );
}

static NTSTATUS find_button_array(
  BLOB b,
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  const UCHAR *report,
  ULONG report_length,
  CAP *found
)
{
  KIND k;
  if (!kind_of(b, type, &k)) {
    return HIDP_STATUS_INVALID_REPORT_TYPE;
  }

  if (!k.Length) {
    return HIDP_STATUS_REPORT_DOES_NOT_EXIST;
  }

  if ((USHORT)report_length != k.Length) {
    return HIDP_STATUS_INVALID_REPORT_LENGTH;
  }

  BOOLEAN wrong_id = FALSE;
  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if (!(c.Flags & CAP_BUTTON) || (page && c.Page != page) ||
        !link_matches(link, c.Link)) {
      continue;
    }

    if ((c.Flags & CAP_RANGE) ? usage_matches(&c, usage)
                              : (c.UsageMin == usage && c.ReportCount == 1)) {
      return HIDP_STATUS_NOT_BUTTON_ARRAY;
    }

    if ((c.Flags & CAP_RANGE) || c.UsageMin != usage) {
      continue;
    }

    if (!id_matches(&c, report)) {
      wrong_id = TRUE;
      continue;
    }

    *found = c;
    return HIDP_STATUS_SUCCESS;
  }

  return wrong_id ? HIDP_STATUS_INCOMPATIBLE_REPORT_ID
                  : HIDP_STATUS_USAGE_NOT_FOUND;
}

NTSTATUS NTAPI HidP_GetButtonArray(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PHIDP_BUTTON_ARRAY_DATA list,
  PUSHORT length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  BLOB b = (BLOB)data;
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  memset(list, 0, (*length) * sizeof(*list));

  CAP c;
  NTSTATUS status = find_button_array(
    b, type, page, link, usage, (const UCHAR *)report, report_length, &c
  );
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  ULONG count = 0;
  ULONG room = *length;
  for (ULONG k = 0; k < c.ReportCount; k++) {
    if (!read_bits(
          (const UCHAR *)report, report_length, field_offset(&c) + k, 1
        )) {
      continue;
    }

    if (count < room) {
      list[count] = (HIDP_BUTTON_ARRAY_DATA){(USHORT)k, TRUE};
    }

    count++;
  }

  *length = (USHORT)count;
  return count > room ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_SetButtonArray(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PHIDP_BUTTON_ARRAY_DATA list,
  USHORT length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  BLOB b = (BLOB)data;
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  CAP c;
  NTSTATUS status = find_button_array(
    b, type, page, link, usage, (const UCHAR *)report, report_length, &c
  );
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  for (ULONG i = 0; i < length; i++) {
    if (list[i].ArrayIndex > c.ReportCount) {
      return HIDP_STATUS_DATA_INDEX_OUT_OF_RANGE;
    }

    ULONG bit = field_offset(&c) + list[i].ArrayIndex;
    if (bit / 8 >= report_length) {
      return HIDP_STATUS_INVALID_REPORT_LENGTH;
    }

    write_bits((PUCHAR)report, report_length, bit, 1, list[i].On ? 1u : 0u);
  }

  return HIDP_STATUS_SUCCESS;
}

static NTSTATUS find_value(
  BLOB b,
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  const UCHAR *report,
  ULONG report_length,
  CAP *found,
  ULONG *offset
)
{
  KIND k;
  NTSTATUS status = begin_report(b, type, report_length, &k);
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  BOOLEAN wrong_id = FALSE;
  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if ((c.Flags & CAP_BUTTON) || c.Page != page ||
        !link_matches(link, c.Link) || !usage_matches(&c, usage)) {
      continue;
    }

    if (!id_matches(&c, report)) {
      wrong_id = TRUE;
      continue;
    }

    *found = c;
    *offset = field_offset(&c) +
              ((c.Flags & CAP_RANGE) ? (usage - c.UsageMin) * c.BitSize : 0u);
    return HIDP_STATUS_SUCCESS;
  }

  return wrong_id ? HIDP_STATUS_INCOMPATIBLE_REPORT_ID
                  : HIDP_STATUS_USAGE_NOT_FOUND;
}

static NTSTATUS get_usage_value_impl(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PULONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length,
  BOOLEAN strict_bounds
)
{
  CAP c;
  ULONG offset;
  NTSTATUS status = find_value(
    (BLOB)data,
    type,
    page,
    link,
    usage,
    (const UCHAR *)report,
    report_length,
    &c,
    &offset
  );
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  if (strict_bounds && !bit_range_in_bounds(offset, c.BitSize, report_length)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  *value = read_bits((const UCHAR *)report, report_length, offset, c.BitSize);
  return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetUsageValue(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PULONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return get_usage_value_impl(
    type, page, link, usage, value, data, report, report_length, FALSE
  );
}

NTSTATUS NTAPI HidP_GetUsageValue2(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PULONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return get_usage_value_impl(
    type, page, link, usage, value, data, report, report_length, TRUE
  );
}

static NTSTATUS get_scaled_usage_value_impl(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PLONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length,
  BOOLEAN strict_bounds
)
{
  CAP c;
  ULONG offset;
  NTSTATUS status = find_value(
    (BLOB)data,
    type,
    page,
    link,
    usage,
    (const UCHAR *)report,
    report_length,
    &c,
    &offset
  );
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  if (strict_bounds && !bit_range_in_bounds(offset, c.BitSize, report_length)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  ULONG bits = read_bits(
    (const UCHAR *)report, report_length, offset, c.BitSize
  );
  LONG raw = sign_extend(bits, c.BitSize);
  LONG scaled;

  if (c.PhysicalMin || c.PhysicalMax) {
    if (!(c.LogicalMax > c.LogicalMin && c.PhysicalMax > c.PhysicalMin)) {
      *value = 0;
      return HIDP_STATUS_BAD_LOG_PHY_VALUES;
    }

    LONG64 num = ((LONG64)raw - c.LogicalMin) *
                 ((LONG64)c.PhysicalMax - c.PhysicalMin);
    LONG64 den = (LONG64)c.LogicalMax - c.LogicalMin;
    scaled = (LONG)(c.PhysicalMin + num / den);
  }
  else {
    if (c.LogicalMax == c.LogicalMin) {
      *value = 0;
      return HIDP_STATUS_BAD_LOG_PHY_VALUES;
    }

    scaled = raw;
  }

  *value = scaled;
  if (c.LogicalMin <= raw && raw <= c.LogicalMax) {
    return HIDP_STATUS_SUCCESS;
  }

  *value = 0;
  return c.HasNull ? HIDP_STATUS_NULL : HIDP_STATUS_VALUE_OUT_OF_RANGE;
}

NTSTATUS NTAPI HidP_GetScaledUsageValue(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PLONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return get_scaled_usage_value_impl(
    type, page, link, usage, value, data, report, report_length, FALSE
  );
}

NTSTATUS NTAPI HidP_GetScaledUsageValue2(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PLONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return get_scaled_usage_value_impl(
    type, page, link, usage, value, data, report, report_length, TRUE
  );
}

NTSTATUS NTAPI HidP_SetUsageValue(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  ULONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  CAP c;
  ULONG offset;
  NTSTATUS status = find_value(
    (BLOB)data,
    type,
    page,
    link,
    usage,
    (const UCHAR *)report,
    report_length,
    &c,
    &offset
  );
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  report[0] = (CHAR)c.ReportId;
  write_bits((PUCHAR)report, report_length, offset, c.BitSize, value);
  return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_SetScaledUsageValue(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  LONG value,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  CAP c;
  ULONG offset;
  NTSTATUS status = find_value(
    (BLOB)data,
    type,
    page,
    link,
    usage,
    (const UCHAR *)report,
    report_length,
    &c,
    &offset
  );
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  report[0] = (CHAR)c.ReportId;
  ULONG top = c.BitSize ? (1u << ((c.BitSize - 1) & 31)) : 0u;
  ULONG raw;

  if (c.PhysicalMin || c.PhysicalMax) {
    if (!(c.LogicalMax > c.LogicalMin && c.PhysicalMax > c.PhysicalMin)) {
      return HIDP_STATUS_BAD_LOG_PHY_VALUES;
    }

    if (c.PhysicalMin <= value && value <= c.PhysicalMax) {
      LONG64 num = ((LONG64)value - c.PhysicalMin) *
                   ((LONG64)c.LogicalMax - c.LogicalMin + 1);
      LONG64 den = (LONG64)c.PhysicalMax - c.PhysicalMin + 1;
      LONG scaled = (LONG)(c.LogicalMin + num / den);
      raw = scaled >= 0 ? ((ULONG)scaled & (top - 1)) : ((ULONG)scaled | top);
    }
    else if (c.HasNull) {
      raw = top;
    }
    else {
      return HIDP_STATUS_VALUE_OUT_OF_RANGE;
    }
  }
  else {
    if (c.LogicalMax == c.LogicalMin) {
      return HIDP_STATUS_BAD_LOG_PHY_VALUES;
    }

    if (c.LogicalMin <= value && value <= c.LogicalMax) {
      raw = value >= 0 ? ((ULONG)value & (top - 1)) : ((ULONG)value | top);
    }
    else if (c.HasNull) {
      raw = top;
    }
    else {
      return HIDP_STATUS_VALUE_OUT_OF_RANGE;
    }
  }

  write_bits((PUCHAR)report, report_length, offset, c.BitSize, raw);
  return HIDP_STATUS_SUCCESS;
}

static NTSTATUS value_array_impl(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PCHAR buffer,
  USHORT buffer_length,
  BLOB b,
  PCHAR report,
  ULONG report_length,
  BOOLEAN set
)
{
  KIND k;
  NTSTATUS status = begin_report(b, type, report_length, &k);
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  BOOLEAN wrong_id = FALSE;
  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if ((c.Flags & CAP_BUTTON) || c.Page != page ||
        !link_matches(link, c.Link)) {
      continue;
    }

    if ((c.Flags & CAP_RANGE) ? usage_matches(&c, usage)
                              : (c.UsageMin == usage && c.ReportCount == 1)) {
      return HIDP_STATUS_NOT_VALUE_ARRAY;
    }

    if ((c.Flags & CAP_RANGE) || c.UsageMin != usage) {
      continue;
    }

    if (!id_matches(&c, (const UCHAR *)report)) {
      wrong_id = TRUE;
      continue;
    }

    if (8u * buffer_length < (ULONG)c.ReportCount * c.BitSize) {
      return HIDP_STATUS_BUFFER_TOO_SMALL;
    }

    if (c.BitSize % 8) {
      return HIDP_STATUS_NOT_IMPLEMENTED;
    }

    ULONG bytes = (ULONG)c.ReportCount * c.BitSize / 8;
    ULONG offset = field_offset(&c);
    if (set) {
      report[0] = (CHAR)c.ReportId;
    }

    if ((offset % 8) == 0 && offset / 8 + bytes <= report_length) {
      if (set) {
        memcpy(report + offset / 8, buffer, bytes);
      }
      else {
        memcpy(buffer, report + offset / 8, bytes);
      }
      return HIDP_STATUS_SUCCESS;
    }

    for (ULONG n = 0; n < bytes; n++) {
      if (set) {
        write_bits(
          (PUCHAR)report, report_length, offset + 8 * n, 8, (UCHAR)buffer[n]
        );
      }
      else {
        buffer[n] = (CHAR)read_bits(
          (const UCHAR *)report, report_length, offset + 8 * n, 8
        );
      }
    }

    return HIDP_STATUS_SUCCESS;
  }

  return wrong_id ? HIDP_STATUS_INCOMPATIBLE_REPORT_ID
                  : HIDP_STATUS_USAGE_NOT_FOUND;
}

NTSTATUS NTAPI HidP_GetUsageValueArray(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PCHAR buffer,
  USHORT buffer_length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return value_array_impl(
    type,
    page,
    link,
    usage,
    buffer,
    buffer_length,
    (BLOB)data,
    report,
    report_length,
    FALSE
  );
}

NTSTATUS NTAPI HidP_SetUsageValueArray(
  HIDP_REPORT_TYPE type,
  USAGE page,
  USHORT link,
  USAGE usage,
  PCHAR buffer,
  USHORT buffer_length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  return value_array_impl(
    type,
    page,
    link,
    usage,
    buffer,
    buffer_length,
    (BLOB)data,
    report,
    report_length,
    TRUE
  );
}

NTSTATUS NTAPI HidP_GetData(
  HIDP_REPORT_TYPE type,
  PHIDP_DATA list,
  PULONG length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  BLOB b = (BLOB)data;
  KIND k;
  NTSTATUS status = begin_report(b, type, report_length, &k);
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  const UCHAR *r = (const UCHAR *)report;
  ULONG count = 0;
  ULONG room = *length;

  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if ((!(c.Flags & CAP_RANGE) && c.ReportCount != 1) || !id_matches(&c, r)) {
      continue;
    }

    ULONG offset = field_offset(&c);
    if (!(c.Flags & CAP_BUTTON)) {
      for (ULONG f = 0; f < c.ReportCount; f++) {
        if (count < room) {
          list[count] = (HIDP_DATA){
            .DataIndex = (USHORT)(c.DataMin + f),
            .RawValue = read_bits(
              r, report_length, offset + f * c.BitSize, c.BitSize
            ),
          };
        }
        count++;
      }
    }
    else if (c.BitSize == 1) {
      for (ULONG bit = 0; bit < c.ReportCount; bit++) {
        if (!read_bits(r, report_length, offset + bit, 1)) {
          continue;
        }

        if (count < room) {
          list[count].DataIndex = (USHORT)(
            c.DataMin + ((c.Flags & CAP_RANGE) ? bit : 0u)
          );
          list[count].Reserved = 0;
          list[count].RawValue = 0;
          list[count].On = TRUE;
        }
        count++;
      }
    }
    else {
      ULONG last = run_end(b, &k, i);
      CAP end = cap_read(b, last);
      for (ULONG slot = 0; slot < c.ReportCount; slot++) {
        ULONG value = read_bits(
          r, report_length, offset + slot * c.BitSize, c.BitSize
        );
        if (!value) {
          continue;
        }

        if (count < room) {
          list[count].DataIndex = (USHORT)(
            end.DataMin + value - (end.UsageMin ? 1u : 0u)
          );
          list[count].Reserved = 0;
          list[count].RawValue = 0;
          list[count].On = TRUE;
        }
        count++;
      }

      i = last;
    }
  }

  *length = count;
  return room >= count ? HIDP_STATUS_SUCCESS : HIDP_STATUS_BUFFER_TOO_SMALL;
}

static NTSTATUS set_datum(
  BLOB b,
  const KIND *k,
  const HIDP_DATA *d,
  PUCHAR report,
  ULONG report_length
)
{
  if (!report_length) {
    return HIDP_STATUS_INVALID_REPORT_LENGTH;
  }

  BOOLEAN wrong_id = FALSE;
  BOOLEAN not_pressed = FALSE;
  BOOLEAN full = FALSE;

  for (ULONG i = k->First; i < k->Last; i++) {
    CAP c = cap_read(b, i);
    if (d->DataIndex < c.DataMin || d->DataIndex > c.DataMax) {
      continue;
    }

    if (!(c.Flags & CAP_RANGE) && c.ReportCount > 1 &&
        !((c.Flags & CAP_BUTTON) && c.BitSize > 1)) {
      return HIDP_STATUS_IS_VALUE_ARRAY;
    }

    if (!id_matches(&c, report)) {
      wrong_id = TRUE;
      continue;
    }

    if (!report[0]) {
      report[0] = c.ReportId;
    }

    ULONG offset = field_offset(&c);
    ULONG index = d->DataIndex - c.DataMin;

    if (!(c.Flags & CAP_BUTTON)) {
      write_bits(
        report, report_length, offset + index * c.BitSize, c.BitSize,
        d->RawValue
      );
      return HIDP_STATUS_SUCCESS;
    }

    if (c.BitSize == 1) {
      ULONG bit = offset + index;
      if (bit / 8 >= report_length) {
        return HIDP_STATUS_INVALID_REPORT_LENGTH;
      }

      if (d->On) {
        write_bits(report, report_length, bit, 1, 1);
        return HIDP_STATUS_SUCCESS;
      }

      if (read_bits(report, report_length, bit, 1)) {
        write_bits(report, report_length, bit, 1, 0);
        return HIDP_STATUS_SUCCESS;
      }

      not_pressed = TRUE;
      continue;
    }

    ULONG first = i;
    while (first > k->First &&
           (cap_read(b, first - 1).Flags & CAP_ARRAY_MORE)) {
      first--;
    }

    CAP head = cap_read(b, first);
    ULONG value = d->DataIndex - c.DataMin + (c.UsageMin ? 1u : 0u);
    ULONG base = field_offset(&head);

    for (ULONG slot = 0; slot < head.ReportCount; slot++) {
      ULONG at = base + slot * head.BitSize;
      ULONG current = read_bits(report, report_length, at, head.BitSize);
      if (d->On && !current) {
        write_bits(report, report_length, at, head.BitSize, value);
        return HIDP_STATUS_SUCCESS;
      }

      if (!d->On && current == value) {
        for (ULONG next = slot + 1; next < head.ReportCount; next++) {
          ULONG next_val = read_bits(
            report, report_length, base + next * head.BitSize, head.BitSize
          );
          write_bits(
            report,
            report_length,
            base + (next - 1) * head.BitSize,
            head.BitSize,
            next_val
          );
        }

        write_bits(
          report,
          report_length,
          base + (head.ReportCount - 1) * head.BitSize,
          head.BitSize,
          0
        );
        return HIDP_STATUS_SUCCESS;
      }
    }

    if (d->On) {
      full = TRUE;
    }
    else {
      not_pressed = TRUE;
    }
  }

  if (wrong_id) {
    return HIDP_STATUS_INCOMPATIBLE_REPORT_ID;
  }

  if (not_pressed) {
    return HIDP_STATUS_BUTTON_NOT_PRESSED;
  }

  if (full) {
    return HIDP_STATUS_BUFFER_TOO_SMALL;
  }

  return HIDP_STATUS_DATA_INDEX_NOT_FOUND;
}

NTSTATUS NTAPI HidP_SetData(
  HIDP_REPORT_TYPE type,
  PHIDP_DATA list,
  PULONG length,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  BLOB b = (BLOB)data;
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  KIND k;
  if (!kind_of(b, type, &k)) {
    return HIDP_STATUS_INVALID_REPORT_TYPE;
  }

  if ((USHORT)report_length != k.Length) {
    return HIDP_STATUS_INVALID_REPORT_LENGTH;
  }

  NTSTATUS status = HIDP_STATUS_REPORT_DOES_NOT_EXIST;
  if (!k.Length) {
    return status;
  }

  ULONG applied = 0;
  for (; applied < *length; applied++) {
    status = set_datum(b, &k, &list[applied], (PUCHAR)report, report_length);
    if (status != HIDP_STATUS_SUCCESS) {
      break;
    }
  }

  *length = applied;
  return status;
}

NTSTATUS NTAPI HidP_InitializeReportForID(
  HIDP_REPORT_TYPE type,
  UCHAR id,
  PHIDP_PREPARSED_DATA data,
  PCHAR report,
  ULONG report_length
)
{
  BLOB b = (BLOB)data;
  KIND k;
  NTSTATUS status = begin_report(b, type, report_length, &k);
  if (status != HIDP_STATUS_SUCCESS) {
    return status;
  }

  memset(report, 0, report_length);
  report[0] = (CHAR)id;
  status = HIDP_STATUS_REPORT_DOES_NOT_EXIST;

  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if (c.ReportId != id) {
      continue;
    }

    status = HIDP_STATUS_SUCCESS;
    if ((c.Flags & (CAP_BUTTON | CAP_CONSTANT | CAP_ALIAS)) || !c.HasNull) {
      continue;
    }

    ULONG mask = c.BitSize >= 32 ? 0xFFFFFFFFu : ((1u << c.BitSize) - 1u);
    ULONG null_val = c.LogicalMax >= c.LogicalMin
                       ? ((ULONG)(c.LogicalMin - 1) & mask)
                       : 0u;
    if (!null_val ||
        ((LONG)null_val >= c.LogicalMin && (LONG)null_val <= c.LogicalMax)) {
      continue;
    }

    ULONG fields = (c.Flags & CAP_RANGE) ? c.ReportCount : 1u;
    for (ULONG f = 0; f < fields; f++) {
      write_bits(
        (PUCHAR)report,
        report_length,
        field_offset(&c) + f * c.BitSize,
        c.BitSize,
        null_val
      );
    }
  }

  return status;
}

NTSTATUS NTAPI HidP_SysPowerCaps(PHIDP_PREPARSED_DATA ppd, PULONG output_buffer)
{
  *output_buffer = get32((BLOB)ppd + 12);
  return STATUS_SUCCESS;
}

static NTSTATUS sys_power_event_impl(
  PCHAR hid_packet,
  USHORT hid_packet_length,
  PHIDP_PREPARSED_DATA ppd,
  PULONG output_buffer,
  BOOLEAN strict_bounds
)
{
  *output_buffer = 0;
  if (!get32((BLOB)ppd + 12)) {
    return STATUS_NOT_SUPPORTED;
  }

  USAGE usages[32];
  ULONG count = RTL_NUMBER_OF(usages);
  NTSTATUS status = strict_bounds
    ? HidP_GetUsages2(
        HidP_Input,
        HID_USAGE_PAGE_GENERIC,
        0,
        usages,
        &count,
        ppd,
        hid_packet,
        (ULONG)hid_packet_length
      )
    : HidP_GetUsages(
        HidP_Input,
        HID_USAGE_PAGE_GENERIC,
        0,
        usages,
        &count,
        ppd,
        hid_packet,
        (ULONG)hid_packet_length
      );
  if (!NT_SUCCESS(status)) {
    return status;
  }

  for (ULONG i = 0; i < count; i++) {
    switch (usages[i]) {
      case HID_USAGE_GENERIC_SYSCTL_POWER:
        *output_buffer |= SYS_BUTTON_POWER;
        break;

      case HID_USAGE_GENERIC_SYSCTL_SLEEP:
        *output_buffer |= SYS_BUTTON_SLEEP;
        break;

      case HID_USAGE_GENERIC_SYSCTL_WAKE:
        *output_buffer |= SYS_BUTTON_WAKE;
        break;

      default:
        break;
    }
  }

  return status;
}

NTSTATUS NTAPI HidP_SysPowerEvent(
  PCHAR hid_packet,
  USHORT hid_packet_length,
  PHIDP_PREPARSED_DATA ppd,
  PULONG output_buffer
)
{
  return sys_power_event_impl(
    hid_packet, hid_packet_length, ppd, output_buffer, FALSE
  );
}

NTSTATUS NTAPI HidP_SysPowerEvent2(
  PCHAR hid_packet,
  USHORT hid_packet_length,
  PHIDP_PREPARSED_DATA ppd,
  PULONG output_buffer
)
{
  return sys_power_event_impl(
    hid_packet, hid_packet_length, ppd, output_buffer, TRUE
  );
}

static BOOLEAN usage_in_list(const USAGE *list, ULONG length, USAGE usage)
{
  for (ULONG i = 0; i < length && list[i]; i++) {
    if (list[i] == usage) {
      return TRUE;
    }
  }

  return FALSE;
}

NTSTATUS NTAPI HidP_UsageListDifference(
  PUSAGE previous,
  PUSAGE current,
  PUSAGE broken,
  PUSAGE made,
  ULONG length
)
{
  ULONG b = 0;
  ULONG m = 0;

  for (ULONG i = 0; i < length && previous[i]; i++) {
    if (!usage_in_list(current, length, previous[i])) {
      broken[b++] = previous[i];
    }
  }

  for (ULONG i = 0; i < length && current[i]; i++) {
    if (!usage_in_list(previous, length, current[i])) {
      made[m++] = current[i];
    }
  }

  while (b < length) {
    broken[b++] = 0;
  }

  while (m < length) {
    made[m++] = 0;
  }

  return HIDP_STATUS_SUCCESS;
}

static ULONG pack_uap(USAGE_AND_PAGE v)
{
  return (ULONG)v.Usage | ((ULONG)v.UsagePage << 16);
}

static BOOLEAN uap_in_list(
  const USAGE_AND_PAGE *list,
  ULONG length,
  ULONG packed
)
{
  for (ULONG i = 0; i < length; i++) {
    ULONG cur = pack_uap(list[i]);
    if (!cur) {
      break;
    }
    if (cur == packed) {
      return TRUE;
    }
  }

  return FALSE;
}

NTSTATUS NTAPI HidP_UsageAndPageListDifference(
  PUSAGE_AND_PAGE previous,
  PUSAGE_AND_PAGE current,
  PUSAGE_AND_PAGE broken,
  PUSAGE_AND_PAGE made,
  ULONG length
)
{
  ULONG b = 0;
  ULONG m = 0;

  for (ULONG i = 0; i < length; i++) {
    ULONG cur = pack_uap(previous[i]);
    if (!cur) {
      break;
    }
    if (!uap_in_list(current, length, cur)) {
      broken[b++] = previous[i];
    }
  }

  for (ULONG i = 0; i < length; i++) {
    ULONG cur = pack_uap(current[i]);
    if (!cur) {
      break;
    }
    if (!uap_in_list(previous, length, cur)) {
      made[m++] = current[i];
    }
  }

  while (b < length) {
    broken[b++] = (USAGE_AND_PAGE){0, 0};
  }

  while (m < length) {
    made[m++] = (USAGE_AND_PAGE){0, 0};
  }

  return HIDP_STATUS_SUCCESS;
}

enum {
  SC_NAV = 0xF0u,
  SC_MOD = 0xF1u,
  SC_LANG = 0xF2u,
  SC_PRINT = 0xF3u,
  SC_UNKNOWN = 0u,
};

#define SC_SPECIAL(kind, index) ((kind) | ((index) << 8))

static const ULONG g_kbd_scancodes[0x100] = {
  [0x04] = 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23,
  [0x0C] = 0x17, 0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19,
  [0x14] = 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D,
  [0x1C] = 0x15, 0x2C, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
  [0x24] = 0x08, 0x09, 0x0A, 0x0B, 0x1C, 0x01, 0x0E, 0x0F,
  [0x2C] = 0x39, 0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, 0x27,
  [0x34] = 0x28, 0x29, 0x33, 0x34, 0x35, SC_SPECIAL(SC_MOD, 8), 0x3B, 0x3C,
  [0x3C] = 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44,
  [0x44] = 0x57, 0x58, SC_PRINT, SC_SPECIAL(SC_MOD, 9), 0x451DE1,
  [0x49] = SC_SPECIAL(SC_NAV, 0), SC_SPECIAL(SC_NAV, 1),
  [0x4B] = SC_SPECIAL(SC_NAV, 2), SC_SPECIAL(SC_NAV, 3),
  [0x4D] = SC_SPECIAL(SC_NAV, 4), SC_SPECIAL(SC_NAV, 5),
  [0x4F] = SC_SPECIAL(SC_NAV, 6), SC_SPECIAL(SC_NAV, 7),
  [0x51] = SC_SPECIAL(SC_NAV, 8), SC_SPECIAL(SC_NAV, 9),
  [0x53] = SC_SPECIAL(SC_MOD, 10), 0x35E0, 0x37, 0x4A, 0x4E, 0x1CE0, 0x4F,
  [0x5A] = 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49,
  [0x62] = 0x52, 0x53, 0x56, 0x5DE0, 0x5EE0, 0x59, 0x64, 0x65,
  [0x6A] = 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D,
  [0x72] = 0x6E, 0x76,
  [0x85] = 0x7E,
  [0x87] = 0x73, 0x70, 0x7D, 0x79, 0x7B, 0x5C,
  [0x90] = SC_SPECIAL(SC_LANG, 0), SC_SPECIAL(SC_LANG, 1), 0x78, 0x77, 0x76,
  [0xE0] = SC_SPECIAL(SC_MOD, 0), SC_SPECIAL(SC_MOD, 1),
  [0xE2] = SC_SPECIAL(SC_MOD, 2), SC_SPECIAL(SC_MOD, 3),
  [0xE4] = SC_SPECIAL(SC_MOD, 4), SC_SPECIAL(SC_MOD, 5),
  [0xE6] = SC_SPECIAL(SC_MOD, 6), SC_SPECIAL(SC_MOD, 7),
  [0xE9] = 0x5EE0, 0x5FE0, 0x63E0,
};

static const USHORT g_nav_scancodes[10] = {
  0x52E0, 0x47E0, 0x49E0, 0x53E0, 0x4FE0,
  0x51E0, 0x4DE0, 0x4BE0, 0x50E0, 0x48E0,
};

static const USHORT g_mod_scancodes[11] = {
  0x1D, 0x2A, 0x38, 0x5BE0, 0x1DE0, 0x36,
  0x38E0, 0x5CE0, 0x3A, 0x46, 0x45,
};

static const struct {
  USAGE Usage;
  ULONG Code;
} g_consumer_scancodes[] = {
  {0x0224, 0x6AE0},
  {0x0225, 0x69E0},
  {0x0226, 0x68E0},
  {0x0227, 0x67E0},
  {0x0221, 0x65E0},
  {0x022A, 0x66E0},
  {0x0223, 0x32E0},
  {0x018A, 0x6CE0},
};

static BOOLEAN emit_scancodes(
  PHIDP_INSERT_SCANCODES insert,
  PVOID context,
  ULONG codes,
  BOOLEAN broken
)
{
  CHAR bytes[4];
  ULONG n = 0;

  for (; n < 4 && ((codes >> (8 * n)) & 0xFFu); n++) {
    bytes[n] = (CHAR)(((codes >> (8 * n)) & 0xFFu) | (broken ? 0x80u : 0u));
  }

  return insert(context, bytes, n);
}

static NTSTATUS translate_kbd_usage(
  USAGE usage,
  HIDP_KEYBOARD_DIRECTION action,
  PHIDP_KEYBOARD_MODIFIER_STATE state,
  PHIDP_INSERT_SCANCODES insert,
  PVOID context
)
{
  BOOLEAN broken = (action == HidP_Keyboard_Break);
  ULONG entry = usage < 0x100 ? g_kbd_scancodes[usage] : SC_UNKNOWN;
  if (entry == SC_UNKNOWN) {
    return HIDP_STATUS_I8042_TRANS_UNKNOWN;
  }

  if (usage == 0x48 && (state->ul & 0x11u)) {
    entry = 0x46E0;
  }

  if ((entry & 0xF0u) != 0xF0u) {
    emit_scancodes(insert, context, entry, broken);
    return HIDP_STATUS_SUCCESS;
  }

  ULONG index = entry >> 8;
  switch (entry & 0xFFu) {
    case SC_NAV:
      if (index >= RTL_NUMBER_OF(g_nav_scancodes)) {
        return HIDP_STATUS_I8042_TRANS_UNKNOWN;
      }

      if ((state->ul & (1u << 10)) && !broken) {
        emit_scancodes(insert, context, 0x2AE0, FALSE);
      }
      emit_scancodes(insert, context, g_nav_scancodes[index], broken);
      if ((state->ul & (1u << 10)) && broken) {
        emit_scancodes(insert, context, 0x2AE0, TRUE);
      }
      return HIDP_STATUS_SUCCESS;

    case SC_MOD:
      if (index >= RTL_NUMBER_OF(g_mod_scancodes)) {
        return HIDP_STATUS_I8042_TRANS_UNKNOWN;
      }

      if (index < 8) {
        if (broken) {
          state->ul &= ~(1u << index);
        }
        else if (action == HidP_Keyboard_Make) {
          state->ul |= 1u << index;
        }
      }
      else if (broken) {
        state->ul &= ~(1u << (index + 16));
      }
      else if (action == HidP_Keyboard_Make &&
               !(state->ul & (1u << (index + 16)))) {
        state->ul ^= 1u << index;
        state->ul |= 1u << (index + 16);
      }

      emit_scancodes(insert, context, g_mod_scancodes[index], broken);
      return HIDP_STATUS_SUCCESS;

    case SC_LANG: {
      if (index > 1 ||
          (action != HidP_Keyboard_Break && action != HidP_Keyboard_Make)) {
        return HIDP_STATUS_I8042_TRANS_UNKNOWN;
      }

      ULONG code = index ? 0xF1u : 0xF2u;
      emit_scancodes(
        insert, context, broken ? (0xE1u | (code << 8)) : code, broken
      );
      return HIDP_STATUS_SUCCESS;
    }

    case SC_PRINT:
      if (state->ul & 0x44u) {
        emit_scancodes(insert, context, 0x54, broken);
      }
      else if (state->ul & 0x33u) {
        emit_scancodes(insert, context, 0x37E0, broken);
      }
      else if (!broken) {
        emit_scancodes(insert, context, 0x2AE0, FALSE);
        emit_scancodes(insert, context, 0x37E0, FALSE);
      }
      else {
        emit_scancodes(insert, context, 0x37E0, TRUE);
        emit_scancodes(insert, context, 0x2AE0, TRUE);
      }
      return HIDP_STATUS_SUCCESS;

    default:
      return HIDP_STATUS_I8042_TRANS_UNKNOWN;
  }
}

NTSTATUS NTAPI HidP_TranslateUsagesToI8042ScanCodes(
  PUSAGE list,
  ULONG length,
  HIDP_KEYBOARD_DIRECTION action,
  PHIDP_KEYBOARD_MODIFIER_STATE state,
  PHIDP_INSERT_SCANCODES insert,
  PVOID context
)
{
  for (ULONG i = 0; i < length && list[i]; i++) {
    NTSTATUS status = translate_kbd_usage(
      list[i], action, state, insert, context
    );
    if (status != HIDP_STATUS_SUCCESS) {
      return status;
    }
  }

  return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_TranslateUsageAndPagesToI8042ScanCodes(
  PUSAGE_AND_PAGE list,
  ULONG length,
  HIDP_KEYBOARD_DIRECTION action,
  PHIDP_KEYBOARD_MODIFIER_STATE state,
  PHIDP_INSERT_SCANCODES insert,
  PVOID context
)
{
  BOOLEAN broken = (action == HidP_Keyboard_Break);

  for (ULONG i = 0; i < length && list[i].Usage; i++) {
    if (list[i].UsagePage == HID_USAGE_PAGE_KEYBOARD) {
      NTSTATUS status = translate_kbd_usage(
        list[i].Usage, action, state, insert, context
      );
      if (status != HIDP_STATUS_SUCCESS) {
        return status;
      }
      continue;
    }

    if (list[i].UsagePage == HID_USAGE_PAGE_CONSUMER) {
      ULONG code = 0;
      for (ULONG j = 0; j < RTL_NUMBER_OF(g_consumer_scancodes); j++) {
        if (g_consumer_scancodes[j].Usage == list[i].Usage) {
          code = g_consumer_scancodes[j].Code;
          break;
        }
      }

      if (!code) {
        return HIDP_STATUS_I8042_TRANS_UNKNOWN;
      }

      emit_scancodes(insert, context, code, broken);
      continue;
    }

    return HIDP_STATUS_I8042_TRANS_UNKNOWN;
  }

  return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetExtendedAttributes(
  HIDP_REPORT_TYPE type,
  USHORT index,
  PHIDP_PREPARSED_DATA data,
  PHIDP_EXTENDED_ATTRIBUTES attributes,
  PULONG length
)
{
  BLOB b = (BLOB)data;
  if (!signed_ok(b)) {
    return HIDP_STATUS_INVALID_PREPARSED_DATA;
  }

  KIND k;
  if (!kind_of(b, type, &k)) {
    return HIDP_STATUS_INVALID_REPORT_TYPE;
  }

  for (ULONG i = k.First; i < k.Last; i++) {
    CAP c = cap_read(b, i);
    if (index < c.DataMin || index > c.DataMax) {
      continue;
    }

    /* Windows x64 copies unknown global tokens at byte offset 12. */
    ULONG tokens = c.Flags >> 28;
    ULONG at = sizeof(PVOID) == 8 ? 12u : 8u;
    ULONG room = *length;
    ULONG need = 8u * tokens + at;
    PUCHAR out = (PUCHAR)attributes;

    memset(out, 0, room);
    if (room) {
      out[0] = (UCHAR)tokens;
    }

    if (room > at) {
      ULONG copy_end = room < need ? room : need;
      memcpy(out + at, c.Raw + 28, copy_end - at);
    }

    return room < need ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_SUCCESS;
  }

  return HIDP_STATUS_DATA_INDEX_NOT_FOUND;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
  (void)registry;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
  (void)driver;
  (void)registry;
  return STATUS_SUCCESS;
}
