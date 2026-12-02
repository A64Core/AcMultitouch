/*
 * Copyright (c) 2026, A64Core Contributors. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ac_mt {

// ============================================================================
// Windows Precision Touchpad (HID 0x0D:0x05) Descriptor Parser & Stripper
// ============================================================================

static constexpr size_t   kMaxPtpContacts        = 10u;
static constexpr size_t   kMaxPtpStripRanges     = 4u;
static constexpr uint32_t kDefaultSurfaceWidthMm = 11000u; // 110.00 mm (in 0.01 mm units)
static constexpr uint32_t kDefaultSurfaceHgtMm   = 6800u;  // 68.00 mm (in 0.01 mm units)
static constexpr uint32_t kMinSurfaceMm100       = 3000u;  // 30.00 mm
static constexpr uint32_t kMaxSurfaceMm100       = 25000u; // 250.00 mm

struct PtpBitField {
  uint16_t bitOff  = 0u;
  uint16_t bitSize = 0u;
  int32_t  logMin  = 0;
  int32_t  logMax  = 0;
  int32_t  physMin = 0;
  int32_t  physMax = 0;
  uint32_t unit    = 0u;
  int8_t   unitExp = 0;
  bool     present = false;
};

struct PtpContactLayout {
  PtpBitField confidence;
  PtpBitField tipSwitch;
  PtpBitField contactId;
  PtpBitField x;
  PtpBitField y;
  PtpBitField width;
  PtpBitField height;
  PtpBitField pressure;
};

struct PtpDescriptorInfo {
  bool             valid         = false;
  uint8_t          inputReportId = 0u;
  uint32_t         contactSlots  = 0u;
  PtpContactLayout contacts[kMaxPtpContacts];
  PtpBitField      contactCount;
  PtpBitField      scanTime;
  PtpBitField      button1;
  uint32_t         minInputReportBytes = 0u;

  uint32_t surfaceWidthMm100  = kDefaultSurfaceWidthMm;
  uint32_t surfaceHeightMm100 = kDefaultSurfaceHgtMm;

  bool    hasInputMode      = false;
  uint8_t inputModeReportId = 0u;

  bool    hasSwitchReport  = false;
  uint8_t switchReportId   = 0u;
  uint8_t surfaceSwitchBit = 0u;
  uint8_t buttonSwitchBit  = 1u;

  size_t   stripStart[kMaxPtpStripRanges] = {};
  size_t   stripEnd[kMaxPtpStripRanges]   = {};
  uint32_t stripCount                     = 0u;
};

static inline uint32_t
ReadLe32 (const uint8_t *p)
{
  return static_cast<uint32_t> (p[0]) | (static_cast<uint32_t> (p[1]) << 8) | (static_cast<uint32_t> (p[2]) << 16) |
         (static_cast<uint32_t> (p[3]) << 24);
}

static inline uint32_t
ReadHidUnsigned (const uint8_t *p, size_t dataSize)
{
  if (dataSize == 1u) {
    return p[0];
  }
  if (dataSize == 2u) {
    return static_cast<uint32_t> (p[0]) | (static_cast<uint32_t> (p[1]) << 8);
  }
  if (dataSize == 4u) {
    return ReadLe32 (p);
  }
  return 0u;
}

static inline int32_t
ReadHidSigned (const uint8_t *p, size_t dataSize)
{
  if (dataSize == 1u) {
    return static_cast<int8_t> (p[0]);
  }
  if (dataSize == 2u) {
    uint16_t u = static_cast<uint16_t> (static_cast<uint32_t> (p[0]) | (static_cast<uint32_t> (p[1]) << 8));
    return static_cast<int16_t> (u);
  }
  if (dataSize == 4u) {
    return static_cast<int32_t> (ReadLe32 (p));
  }
  return 0;
}

static inline int8_t
DecodeHidUnitExponent (uint32_t raw)
{
  uint8_t n = static_cast<uint8_t> (raw & 0x0Fu);
  return (n >= 8u) ? static_cast<int8_t> (static_cast<int> (n) - 16) : static_cast<int8_t> (n);
}

static inline uint32_t
ExtractBitFieldU32 (const uint8_t *payload, size_t payloadLen, uint16_t bitOff, uint16_t bitSize)
{
  if ((payload == nullptr) || (bitSize == 0u) || (bitSize > 32u)) {
    return 0u;
  }
  uint32_t endBit = static_cast<uint32_t> (bitOff) + static_cast<uint32_t> (bitSize);
  if (((endBit + 7u) / 8u) > payloadLen) {
    return 0u;
  }
  uint32_t val = 0u;
  for (uint16_t i = 0u; i < bitSize; i++) {
    uint32_t bIdx = static_cast<uint32_t> (bitOff) + i;
    uint8_t  bit  = (payload[bIdx >> 3] >> (bIdx & 7u)) & 1u;
    val |= (static_cast<uint32_t> (bit) << i);
  }
  return val;
}

// Convert HID physical span (physMax - physMin) + Unit/UnitExponent to 0.01 mm units.
// Returns 0 when physical range or unit is missing/invalid.
static inline uint32_t
ComputePhysicalMm100 (const PtpBitField &f)
{
  if (!f.present || (f.physMax <= f.physMin)) {
    return 0u;
  }
  uint64_t span = static_cast<uint64_t> (static_cast<int64_t> (f.physMax) - static_cast<int64_t> (f.physMin));
  uint32_t sys  = f.unit & 0x0Fu;
  uint32_t lenN = (f.unit >> 4) & 0x0Fu;

  // Base numerator in 0.001 mm (micrometers) before applying 10^unitExp:
  //   SI Linear (sys=1, len=1): 1 cm = 10,000 um = 1000 * 0.01 mm
  //   English Linear (sys=3, len=1): 1 inch = 25,400 um = 2540 * 0.01 mm
  uint64_t baseMm100 = 0ULL;
  if ((sys == 1u) && (lenN == 1u)) {
    baseMm100 = 1000ULL;
  } else if ((sys == 3u) && (lenN == 1u)) {
    baseMm100 = 2540ULL;
  } else if (f.unit == 0u) {
    // Some descriptors omit Unit/UnitExponent while encoding physical extents in 0.1 mm or mm.
    // Refuse to guess blindly; caller falls back cleanly using aspect ratio.
    return 0u;
  } else {
    return 0u;
  }

  uint64_t num = span * baseMm100;
  uint64_t den = 1ULL;
  if (f.unitExp > 0) {
    for (int8_t e = 0; e < f.unitExp; e++) {
      if (num > (UINT64_MAX / 10ULL)) {
        return 0u;
      }
      num *= 10ULL;
    }
  } else if (f.unitExp < 0) {
    for (int8_t e = 0; e > f.unitExp; e--) {
      if (den > (UINT64_MAX / 10ULL)) {
        return 0u;
      }
      den *= 10ULL;
    }
  }

  uint64_t mm100 = (num + (den / 2ULL)) / den;
  if ((mm100 < kMinSurfaceMm100) || (mm100 > kMaxSurfaceMm100)) {
    return 0u;
  }
  return static_cast<uint32_t> (mm100);
}

// Parse a HID Report Descriptor to locate a Windows Precision Touchpad (0x0D:0x05)
// collection and its Device Configuration (0x0D:0x0E) Feature Report IDs.
static inline bool
ParsePtpDescriptor (const uint8_t *desc, size_t len, PtpDescriptorInfo *out)
{
  if ((desc == nullptr) || (len == 0u) || (out == nullptr)) {
    return false;
  }
  *out = PtpDescriptorInfo{};

  struct GlobalState {
    uint32_t usagePage   = 0u;
    int32_t  logMin      = 0;
    int32_t  logMax      = 0;
    int32_t  physMin     = 0;
    int32_t  physMax     = 0;
    uint32_t unit        = 0u;
    int8_t   unitExp     = 0;
    uint32_t reportSize  = 0u;
    uint32_t reportCount = 0u;
    uint32_t reportId    = 0u;
  };

  GlobalState g;
  GlobalState gStack[8];
  size_t      gDepth = 0u;

  uint32_t localUsages[32] = {};
  size_t   localUsageCount = 0u;
  bool     hasUsageRange   = false;
  uint32_t usageMin        = 0u;
  uint32_t usageMax        = 0u;

  uint32_t collUsagePage[16] = {};
  uint32_t collUsage[16]     = {};
  size_t   collDepth         = 0u;

  size_t topPreludeStart  = 0u;
  bool   topPreludeActive = false;
  bool   inPtpTopColl     = false;
  bool   inConfigTopColl  = false;
  int    activeContactIdx = -1;

  uint32_t inputBitOff[256]   = {};
  uint32_t featureBitOff[256] = {};

  auto recordField = [&] (PtpBitField &f, uint32_t bitOff) {
    if (!f.present) {
      f.bitOff  = static_cast<uint16_t> (bitOff);
      f.bitSize = static_cast<uint16_t> (g.reportSize);
      f.logMin  = g.logMin;
      f.logMax  = g.logMax;
      f.physMin = g.physMin;
      f.physMax = g.physMax;
      f.unit    = g.unit;
      f.unitExp = g.unitExp;
      f.present = true;
    }
  };

  auto resolveUsage = [&] (uint32_t idx) -> uint32_t {
    if (localUsageCount > 0u) {
      return localUsages[(idx < localUsageCount) ? idx : (localUsageCount - 1u)];
    }
    if (hasUsageRange) {
      uint32_t u = usageMin + idx;
      return (u <= usageMax) ? u : usageMax;
    }
    return 0u;
  };

  size_t pos = 0u;
  while (pos < len) {
    if ((collDepth == 0u) && !topPreludeActive) {
      topPreludeStart  = pos;
      topPreludeActive = true;
    }

    uint8_t prefix  = desc[pos];
    size_t  itemLen = 0u;
    if (prefix == 0xFEu) {
      if ((pos + 3u) > len) {
        break;
      }
      itemLen = 3u + static_cast<size_t> (desc[pos + 1u]);
      if ((pos + itemLen) > len) {
        break;
      }
      pos += itemLen;
      continue;
    }

    uint8_t bSizeCode = prefix & 0x03u;
    size_t  dataSize  = (bSizeCode == 3u) ? 4u : static_cast<size_t> (bSizeCode);
    itemLen           = 1u + dataSize;
    if ((pos + itemLen) > len) {
      break;
    }

    uint8_t        bType = (prefix >> 2) & 0x03u;
    uint8_t        bTag  = (prefix >> 4) & 0x0Fu;
    const uint8_t *dptr  = desc + pos + 1u;

    if (bType == 1u) {
      switch (bTag) {
        case 0x00u:
          g.usagePage = ReadHidUnsigned (dptr, dataSize);
          break;
        case 0x01u:
          g.logMin = ReadHidSigned (dptr, dataSize);
          break;
        case 0x02u:
          g.logMax = ReadHidSigned (dptr, dataSize);
          break;
        case 0x03u:
          g.physMin = ReadHidSigned (dptr, dataSize);
          break;
        case 0x04u:
          g.physMax = ReadHidSigned (dptr, dataSize);
          break;
        case 0x05u:
          g.unitExp = DecodeHidUnitExponent (ReadHidUnsigned (dptr, dataSize));
          break;
        case 0x06u:
          g.unit = ReadHidUnsigned (dptr, dataSize);
          break;
        case 0x07u:
          g.reportSize = ReadHidUnsigned (dptr, dataSize);
          break;
        case 0x08u:
          g.reportId = ReadHidUnsigned (dptr, dataSize) & 0xFFu;
          break;
        case 0x09u:
          g.reportCount = ReadHidUnsigned (dptr, dataSize);
          break;
        case 0x0Au:
          if (gDepth < 8u) {
            gStack[gDepth++] = g;
          }
          break;
        case 0x0Bu:
          if (gDepth > 0u) {
            g = gStack[--gDepth];
          }
          break;
        default:
          break;
      }
    } else if (bType == 2u) {
      if (bTag == 0x00u) {
        uint32_t u = ReadHidUnsigned (dptr, dataSize);
        if (dataSize < 4u) {
          u |= (g.usagePage << 16);
        }
        if (localUsageCount < 32u) {
          localUsages[localUsageCount++] = u;
        }
      } else if (bTag == 0x01u) {
        usageMin = ReadHidUnsigned (dptr, dataSize);
        if (dataSize < 4u) {
          usageMin |= (g.usagePage << 16);
        }
        hasUsageRange = true;
      } else if (bTag == 0x02u) {
        usageMax = ReadHidUnsigned (dptr, dataSize);
        if (dataSize < 4u) {
          usageMax |= (g.usagePage << 16);
        }
        hasUsageRange = true;
      }
    } else if (bType == 0u) {
      uint32_t mainVal = ReadHidUnsigned (dptr, dataSize);
      if (bTag == 0x0Au) {
        uint32_t fullU = (localUsageCount > 0u) ? localUsages[0] : (g.usagePage << 16);
        uint32_t up    = fullU >> 16;
        uint32_t u     = fullU & 0xFFFFu;
        if (collDepth < 16u) {
          collUsagePage[collDepth] = up;
          collUsage[collDepth]     = u;
        }
        if (collDepth == 0u) {
          inPtpTopColl     = (up == 0x0Du) && (u == 0x05u);
          inConfigTopColl  = (up == 0x0Du) && (u == 0x0Eu);
          activeContactIdx = -1;
        } else if (inPtpTopColl && (up == 0x0Du) && (u == 0x22u)) {
          if (out->contactSlots < kMaxPtpContacts) {
            activeContactIdx = static_cast<int> (out->contactSlots++);
          } else {
            activeContactIdx = -1;
          }
        }
        collDepth++;
      } else if (bTag == 0x0Cu) {
        if (collDepth > 0u) {
          collDepth--;
          if (collDepth == 0u) {
            if ((inPtpTopColl || inConfigTopColl) && (out->stripCount < kMaxPtpStripRanges)) {
              out->stripStart[out->stripCount] = topPreludeStart;
              out->stripEnd[out->stripCount]   = pos + itemLen;
              out->stripCount++;
            }
            inPtpTopColl     = false;
            inConfigTopColl  = false;
            activeContactIdx = -1;
            topPreludeActive = false;
          } else if (inPtpTopColl && (collUsagePage[collDepth] == 0x0Du) && (collUsage[collDepth] == 0x22u)) {
            activeContactIdx = -1;
          }
        }
      } else if ((bTag == 0x08u) || (bTag == 0x0Bu)) {
        bool      isConst = ((mainVal & 0x01u) != 0u);
        uint32_t  rid     = g.reportId & 0xFFu;
        uint32_t *bitCur  = (bTag == 0x08u) ? &inputBitOff[rid] : &featureBitOff[rid];

        if ((bTag == 0x08u) && inPtpTopColl && !isConst) {
          if (out->inputReportId == 0u) {
            out->inputReportId = static_cast<uint8_t> (rid);
          }
          if (rid == out->inputReportId) {
            for (uint32_t k = 0u; k < g.reportCount; k++) {
              uint32_t fullU = resolveUsage (k);
              uint32_t up    = fullU >> 16;
              uint32_t u     = fullU & 0xFFFFu;
              uint32_t bOff  = *bitCur + (k * g.reportSize);
              if (activeContactIdx >= 0) {
                PtpContactLayout &cl = out->contacts[activeContactIdx];
                if ((up == 0x0Du) && (u == 0x47u)) {
                  recordField (cl.confidence, bOff);
                } else if ((up == 0x0Du) && (u == 0x42u)) {
                  recordField (cl.tipSwitch, bOff);
                } else if ((up == 0x0Du) && (u == 0x51u)) {
                  recordField (cl.contactId, bOff);
                } else if ((up == 0x01u) && (u == 0x30u)) {
                  recordField (cl.x, bOff);
                } else if ((up == 0x01u) && (u == 0x31u)) {
                  recordField (cl.y, bOff);
                } else if ((up == 0x0Du) && (u == 0x48u)) {
                  recordField (cl.width, bOff);
                } else if ((up == 0x0Du) && (u == 0x49u)) {
                  recordField (cl.height, bOff);
                } else if ((up == 0x0Du) && (u == 0x30u)) {
                  recordField (cl.pressure, bOff);
                }
              } else {
                if ((up == 0x0Du) && (u == 0x54u)) {
                  recordField (out->contactCount, bOff);
                } else if ((up == 0x0Du) && (u == 0x56u)) {
                  recordField (out->scanTime, bOff);
                } else if ((up == 0x09u) && (u == 0x01u)) {
                  recordField (out->button1, bOff);
                }
              }
            }
          }
        } else if ((bTag == 0x0Bu) && (inConfigTopColl || inPtpTopColl) && !isConst) {
          for (uint32_t k = 0u; k < g.reportCount; k++) {
            uint32_t fullU = resolveUsage (k);
            uint32_t up    = fullU >> 16;
            uint32_t u     = fullU & 0xFFFFu;
            uint32_t bOff  = *bitCur + (k * g.reportSize);
            if ((up == 0x0Du) && (u == 0x52u)) {
              out->hasInputMode      = true;
              out->inputModeReportId = static_cast<uint8_t> (rid);
            } else if ((up == 0x0Du) && (u == 0x57u)) {
              out->hasSwitchReport  = true;
              out->switchReportId   = static_cast<uint8_t> (rid);
              out->surfaceSwitchBit = static_cast<uint8_t> (bOff & 7u);
            } else if ((up == 0x0Du) && (u == 0x58u)) {
              out->hasSwitchReport = true;
              out->switchReportId  = static_cast<uint8_t> (rid);
              out->buttonSwitchBit = static_cast<uint8_t> (bOff & 7u);
            }
          }
        }

        *bitCur += g.reportSize * g.reportCount;
      }

      localUsageCount = 0u;
      hasUsageRange   = false;
      usageMin        = 0u;
      usageMax        = 0u;
    }

    pos += itemLen;
  }

  if ((out->inputReportId != 0u) && (out->contactSlots > 0u) && out->contacts[0].x.present &&
      out->contacts[0].y.present && out->contacts[0].tipSwitch.present) {
    uint32_t bits            = inputBitOff[out->inputReportId];
    out->minInputReportBytes = 1u + ((bits + 7u) / 8u);

    uint32_t physW = ComputePhysicalMm100 (out->contacts[0].x);
    uint32_t physH = ComputePhysicalMm100 (out->contacts[0].y);
    if ((physW != 0u) && (physH != 0u)) {
      out->surfaceWidthMm100  = physW;
      out->surfaceHeightMm100 = physH;
    } else {
      // Fallback: derive aspect ratio from physical bounds (unitless) or logical bounds.
      int64_t pSpanX =
        static_cast<int64_t> (out->contacts[0].x.physMax) - static_cast<int64_t> (out->contacts[0].x.physMin);
      int64_t pSpanY =
        static_cast<int64_t> (out->contacts[0].y.physMax) - static_cast<int64_t> (out->contacts[0].y.physMin);
      int64_t lSpanX =
        static_cast<int64_t> (out->contacts[0].x.logMax) - static_cast<int64_t> (out->contacts[0].x.logMin);
      int64_t lSpanY =
        static_cast<int64_t> (out->contacts[0].y.logMax) - static_cast<int64_t> (out->contacts[0].y.logMin);
      int64_t refX           = ((pSpanX > 0) && (pSpanY > 0)) ? pSpanX : lSpanX;
      int64_t refY           = ((pSpanX > 0) && (pSpanY > 0)) ? pSpanY : lSpanY;
      out->surfaceWidthMm100 = kDefaultSurfaceWidthMm;
      if ((refX > 0) && (refY > 0)) {
        uint64_t h = (static_cast<uint64_t> (kDefaultSurfaceWidthMm) * static_cast<uint64_t> (refY)) /
                     static_cast<uint64_t> (refX);
        if (h < kMinSurfaceMm100) {
          h = kMinSurfaceMm100;
        }
        if (h > kMaxSurfaceMm100) {
          h = kMaxSurfaceMm100;
        }
        out->surfaceHeightMm100 = static_cast<uint32_t> (h);
      } else {
        out->surfaceHeightMm100 = kDefaultSurfaceHgtMm;
      }
    }

    out->valid = true;
  }
  return out->valid;
}

// Strip raw PTP Digitizer (0x0D:0x05) and Config (0x0D:0x0E) collections from a composite
// HID Report Descriptor so sibling collections (e.g., Keyboard / Consumer Control) remain
// intact on the transport interface. If no sibling collections remain, emits a minimal
// vendor-defined placeholder collection so IOUSBHostHIDDevice still starts and delivers
// Interrupt IN reports.
static inline bool
StripPtpCollections (const uint8_t *in, size_t inLen, const PtpDescriptorInfo &ptp, uint8_t *out, size_t outCap,
                     size_t *outLen)
{
  if ((in == nullptr) || (out == nullptr) || (outLen == nullptr) || !ptp.valid) {
    return false;
  }

  size_t dst = 0u;
  for (size_t i = 0u; i < inLen; i++) {
    bool skip = false;
    for (uint32_t r = 0u; r < ptp.stripCount; r++) {
      if ((i >= ptp.stripStart[r]) && (i < ptp.stripEnd[r])) {
        skip = true;
        break;
      }
    }
    if (skip) {
      continue;
    }
    if (dst >= outCap) {
      return false;
    }
    out[dst++] = in[i];
  }

  if (dst == 0u) {
    static constexpr uint8_t kVendorPlaceholder[] = {
      0x06u, 0x00u, 0xFFu, // Usage Page (Vendor Defined 0xFF00)
      0x09u, 0x01u,        // Usage (0x01)
      0xA1u, 0x01u,        // Collection (Application)
      0x15u, 0x00u,        //   Logical Minimum (0)
      0x26u, 0xFFu, 0x00u, //   Logical Maximum (255)
      0x75u, 0x08u,        //   Report Size (8)
      0x95u, 0x01u,        //   Report Count (1)
      0x09u, 0x01u,        //   Usage (0x01)
      0x81u, 0x02u,        //   Input (Data, Var, Abs)
      0xC0u,               // End Collection
    };
    if (sizeof (kVendorPlaceholder) > outCap) {
      return false;
    }
    for (size_t k = 0u; k < sizeof (kVendorPlaceholder); k++) {
      out[dst++] = kVendorPlaceholder[k];
    }
  }

  *outLen = dst;
  return true;
}

// ============================================================================
// Apple Native Multitouch Trackpad (MT2 / MTCompactV7, parser-type=1000)
// ============================================================================

// Matches AppleTopCaseDriverV2 "Mac SPI MT - TopCase - 641" + "Actuator Event Driver - TopCase - 641":
//   VendorID = 0x05AC, ProductID = 0x0281 (641), MT Built-In = true, TrackpadEmbedded = true,
//   parser-type = 1000, parser-options = 39, BuildAMDWithMTInit = true.
static constexpr uint16_t kAppleVendorId        = 0x05ACu;
static constexpr uint16_t kAppleTrackpadPid     = 0x0281u;
static constexpr uint16_t kAppleTrackpadVersion = 0x0804u;

static constexpr int32_t kMt2SpanX           = 8134;
static constexpr int32_t kMt2SpanY           = 5206;
static constexpr size_t  kMt2MaxFingers      = 15u;
static constexpr size_t  kMt2HeaderBytes     = 12u;
static constexpr size_t  kMt2FingerBytes     = 9u;
static constexpr size_t  kMt2MaxReportBytes  = kMt2HeaderBytes + (kMt2MaxFingers * kMt2FingerBytes);
static constexpr size_t  kMt2MaxFramesPerPtp = 4u;

static constexpr uint8_t kMt2StateInactive = 0x00u;
static constexpr uint8_t kMt2StateStart    = 0x03u; // NEAR | TRANSITION
static constexpr uint8_t kMt2StateActive   = 0x04u; // CONTACT
static constexpr uint8_t kMt2StateStop     = 0x07u; // CONTACT | NEAR | TRANSITION

static constexpr uint8_t kMt2FingerUndefined = 0x00u;
static constexpr uint8_t kMt2FingerIndex     = 0x02u;

// Standard Apple Trackpad HID Report Descriptor exposing:
//   - Report ID 0x02 (8-byte mouse prefix / fallback)
//   - Report ID 0x3F (16-byte digitizer)
//   - Report ID 0x44 (large vendor MT report capacity)
static constexpr uint8_t kMt2ReportDescriptor[] = {
  0x05u, 0x01u, 0x09u, 0x02u, 0xA1u, 0x01u, 0x09u, 0x01u, 0xA1u, 0x00u, 0x05u, 0x09u, 0x19u, 0x01u, 0x29u, 0x03u,
  0x15u, 0x00u, 0x25u, 0x01u, 0x85u, 0x02u, 0x95u, 0x03u, 0x75u, 0x01u, 0x81u, 0x02u, 0x95u, 0x01u, 0x75u, 0x05u,
  0x81u, 0x01u, 0x05u, 0x01u, 0x09u, 0x30u, 0x09u, 0x31u, 0x15u, 0x81u, 0x25u, 0x7Fu, 0x75u, 0x08u, 0x95u, 0x02u,
  0x81u, 0x06u, 0x95u, 0x04u, 0x75u, 0x08u, 0x81u, 0x01u, 0xC0u, 0xC0u, 0x05u, 0x0Du, 0x09u, 0x05u, 0xA1u, 0x01u,
  0x06u, 0x00u, 0xFFu, 0x09u, 0x0Cu, 0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x75u, 0x08u, 0x95u, 0x10u, 0x85u, 0x3Fu,
  0x81u, 0x22u, 0xC0u, 0x06u, 0x00u, 0xFFu, 0x09u, 0x0Cu, 0xA1u, 0x01u, 0x06u, 0x00u, 0xFFu, 0x09u, 0x0Cu, 0x15u,
  0x00u, 0x26u, 0xFFu, 0x00u, 0x85u, 0x44u, 0x75u, 0x08u, 0x96u, 0x6Bu, 0x05u, 0x81u, 0x00u, 0xC0u,
};

// Companion Apple Actuator HID Report Descriptor (UsagePage 0xFF00, Usage 0x0D)
// required for AppleActuatorHIDEventDriver to pair with 0x05AC:0x0281 click handling.
static constexpr uint8_t kMt2ActuatorReportDescriptor[] = {
  0x06u, 0x00u, 0xFFu, 0x09u, 0x0Du, 0xA1u, 0x01u, 0x06u, 0x00u, 0xFFu, 0x09u, 0x0Du,
  0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x75u, 0x08u, 0x85u, 0x3Fu, 0x96u, 0x0Fu, 0x00u,
  0x81u, 0x02u, 0x09u, 0x0Du, 0x85u, 0x53u, 0x96u, 0x3Fu, 0x00u, 0x91u, 0x02u, 0xC0u,
};

struct Mt2FingerFields {
  int16_t x          = 0; // signed 13-bit [-4096..+4095]
  int16_t y          = 0; // signed 13-bit [-4096..+4095]
  uint8_t finger     = kMt2FingerIndex;
  uint8_t state      = kMt2StateInactive;
  uint8_t touchMajor = 0u;
  uint8_t touchMinor = 0u;
  uint8_t size       = 0u;
  uint8_t pressure   = 0u;
  uint8_t identifier = 0u; // 1..15
  uint8_t angle      = 4u; // pi/2
};

// Pack one 9-byte MT2 finger entry without relying on compiler bitfield layout.
static inline void
PackMt2Finger (const Mt2FingerFields &f, uint8_t out[kMt2FingerBytes])
{
  int32_t cx = f.x;
  int32_t cy = f.y;
  if (cx < -4096) {
    cx = -4096;
  }
  if (cx > 4095) {
    cx = 4095;
  }
  if (cy < -4096) {
    cy = -4096;
  }
  if (cy > 4095) {
    cy = 4095;
  }

  uint32_t ux     = static_cast<uint32_t> (cx) & 0x1FFFu;
  uint32_t uy     = static_cast<uint32_t> (cy) & 0x1FFFu;
  uint32_t finger = static_cast<uint32_t> (f.finger) & 0x07u;
  uint32_t state  = static_cast<uint32_t> (f.state) & 0x07u;
  uint32_t word0  = ux | (uy << 13) | (finger << 26) | (state << 29);

  out[0] = static_cast<uint8_t> (word0 & 0xFFu);
  out[1] = static_cast<uint8_t> ((word0 >> 8) & 0xFFu);
  out[2] = static_cast<uint8_t> ((word0 >> 16) & 0xFFu);
  out[3] = static_cast<uint8_t> ((word0 >> 24) & 0xFFu);
  out[4] = f.touchMajor;
  out[5] = f.touchMinor;
  out[6] = f.size;
  out[7] = f.pressure;
  out[8] = static_cast<uint8_t> ((f.identifier & 0x0Fu) | ((f.angle & 0x07u) << 5));
}

static inline void
PackMt2Header (uint8_t button, int8_t fallbackDx, int8_t fallbackDy, bool touchActive, uint32_t timestampMs,
               uint8_t out[kMt2HeaderBytes])
{
  out[0]  = 0x02u; // Outer USB/SPI simple mouse + MT envelope ID
  out[1]  = button;
  out[2]  = static_cast<uint8_t> (fallbackDx);
  out[3]  = static_cast<uint8_t> (fallbackDy);
  out[4]  = 0x00u;
  out[5]  = 0x00u;
  out[6]  = 0x00u;
  out[7]  = touchActive ? 0x03u : 0x02u;
  out[8]  = 0x31u; // Inner MTCompactV7 report ID
  out[9]  = static_cast<uint8_t> (((timestampMs & 0x1Fu) << 3) | 0x04u);
  out[10] = static_cast<uint8_t> ((timestampMs >> 5) & 0xFFu);
  out[11] = static_cast<uint8_t> ((timestampMs >> 13) & 0xFFu);
}

// Handles AppleMultitouchDevice & AppleMultitouchHIDEventDriverV2 Feature Reports.
class Mt2FeatureResponder {
public:
  void Configure (uint32_t surfaceWidthMm100, uint32_t surfaceHeightMm100)
  {
    mWidthMm100       = (surfaceWidthMm100 > 0u) ? surfaceWidthMm100 : kDefaultSurfaceWidthMm;
    mHeightMm100      = (surfaceHeightMm100 > 0u) ? surfaceHeightMm100 : kDefaultSurfaceHgtMm;
    mPendingInfoQuery = 0x00u;
    mMtEnabled        = false;
  }

  bool IsMtEnabled () const
  {
    return mMtEnabled;
  }

  void HandleSetReport (uint8_t reportId, const uint8_t *data, size_t len)
  {
    if ((data == nullptr) || (len == 0u)) {
      return;
    }
    uint8_t val = ((len >= 2u) && (data[0] == reportId)) ? data[1] : data[0];
    if (reportId == 0x01u) {
      mPendingInfoQuery = val;
    } else if (reportId == 0x02u) {
      mMtEnabled = (val != 0u);
    }
  }

  // Fill outBuf with the complete Feature Report (including leading Report ID byte).
  // Returns bytes written, or 0 if reportId is unsupported or outCap is too small.
  size_t BuildGetReport (uint8_t reportId, uint8_t *outBuf, size_t outCap) const
  {
    if ((outBuf == nullptr) || (outCap == 0u)) {
      return 0u;
    }

    auto emit = [&] (const uint8_t *src, size_t n) -> size_t {
      if (n > outCap) {
        return 0u;
      }
      for (size_t i = 0u; i < n; i++) {
        outBuf[i] = src[i];
      }
      return n;
    };

    if (reportId == 0x00u) {
      const uint8_t b[] = {0x00u, 0x01u};
      return emit (b, sizeof (b));
    }

    if (reportId == 0x01u) {
      uint16_t payloadLen = 0u;
      switch (mPendingInfoQuery) {
        case 0x00u:
          payloadLen = 1u;
          break;
        case 0x7Fu:
          payloadLen = 4u;
          break;
        case 0xA1u:
          payloadLen = 6u;
          break;
        case 0xC8u:
          payloadLen = 1u;
          break;
        case 0xD0u:
          payloadLen = 15u;
          break;
        case 0xD1u:
          payloadLen = 1u;
          break;
        case 0xD3u:
          payloadLen = 12u;
          break;
        case 0xD9u:
          payloadLen = 16u;
          break;
        case 0xDBu:
          payloadLen = 73u;
          break;
        default:
          return 0u;
      }
      const uint8_t b[] = {
        0x01u,
        mPendingInfoQuery,
        0x00u,
        static_cast<uint8_t> (payloadLen & 0xFFu),
        static_cast<uint8_t> ((payloadLen >> 8) & 0xFFu),
      };
      return emit (b, sizeof (b));
    }

    if (reportId == 0x02u) {
      const uint8_t b[] = {0x02u, mMtEnabled ? static_cast<uint8_t> (0x01u) : static_cast<uint8_t> (0x00u)};
      return emit (b, sizeof (b));
    }

    if (reportId == 0xD1u) {
      const uint8_t b[] = {0xD1u, 0x81u};
      return emit (b, sizeof (b));
    }

    if (reportId == 0xD3u) {
      const uint8_t b[] = {
        0xD3u, 0x01u, 0x16u, 0x1Eu, 0x03u, 0x95u, 0x00u, 0x14u, 0x1Eu, 0x62u, 0x05u, 0x00u, 0x00u,
      };
      return emit (b, sizeof (b));
    }

    if (reportId == 0xD0u) {
      const uint8_t b[] = {
        0xD0u, 0x02u, 0x01u, 0x00u, 0x14u, 0x01u, 0x00u, 0x1Eu, 0x00u, 0x02u, 0x14u, 0x02u, 0x01u, 0x0Eu, 0x02u, 0x00u,
      };
      return emit (b, sizeof (b));
    }

    if (reportId == 0xA1u) {
      const uint8_t b[] = {0xA1u, 0x00u, 0x00u, 0x05u, 0x00u, 0xFCu, 0x01u};
      return emit (b, sizeof (b));
    }

    if (reportId == 0xD9u) {
      const uint8_t b[] = {
        0xD9u,
        static_cast<uint8_t> (mWidthMm100 & 0xFFu),
        static_cast<uint8_t> ((mWidthMm100 >> 8) & 0xFFu),
        static_cast<uint8_t> ((mWidthMm100 >> 16) & 0xFFu),
        static_cast<uint8_t> ((mWidthMm100 >> 24) & 0xFFu),
        static_cast<uint8_t> (mHeightMm100 & 0xFFu),
        static_cast<uint8_t> ((mHeightMm100 >> 8) & 0xFFu),
        static_cast<uint8_t> ((mHeightMm100 >> 16) & 0xFFu),
        static_cast<uint8_t> ((mHeightMm100 >> 24) & 0xFFu),
        0x44u,
        0xE3u,
        0x52u,
        0xFFu,
        0xBDu,
        0x1Eu,
        0xE4u,
        0x26u,
      };
      return emit (b, sizeof (b));
    }

    if (reportId == 0x7Fu) {
      const uint8_t b[] = {0x7Fu, 0x00u, 0x00u, 0x00u, 0x00u};
      return emit (b, sizeof (b));
    }

    if (reportId == 0xC8u) {
      const uint8_t b[] = {0xC8u, 0x08u};
      return emit (b, sizeof (b));
    }

    if (reportId == 0xDBu) {
      const uint8_t b[] = {
        0xDBu,
        0x01u,
        0x02u,
        0x00u,
        0xD1u,
        0x81u,
        0x0Du,
        0x00u,
        0xD3u,
        0x01u,
        0x16u,
        0x1Eu,
        0x03u,
        0x95u,
        0x00u,
        0x14u,
        0x1Eu,
        0x62u,
        0x05u,
        0x00u,
        0x00u,
        0x10u,
        0x00u,
        0xD0u,
        0x02u,
        0x01u,
        0x00u,
        0x14u,
        0x01u,
        0x00u,
        0x1Eu,
        0x00u,
        0x02u,
        0x14u,
        0x02u,
        0x01u,
        0x0Eu,
        0x02u,
        0x00u,
        0x07u,
        0x00u,
        0xA1u,
        0x00u,
        0x00u,
        0x05u,
        0x00u,
        0xFCu,
        0x01u,
        0x11u,
        0x00u,
        0xD9u,
        static_cast<uint8_t> (mWidthMm100 & 0xFFu),
        static_cast<uint8_t> ((mWidthMm100 >> 8) & 0xFFu),
        static_cast<uint8_t> ((mWidthMm100 >> 16) & 0xFFu),
        static_cast<uint8_t> ((mWidthMm100 >> 24) & 0xFFu),
        static_cast<uint8_t> (mHeightMm100 & 0xFFu),
        static_cast<uint8_t> ((mHeightMm100 >> 8) & 0xFFu),
        static_cast<uint8_t> ((mHeightMm100 >> 16) & 0xFFu),
        static_cast<uint8_t> ((mHeightMm100 >> 24) & 0xFFu),
        0x44u,
        0xE3u,
        0x52u,
        0xFFu,
        0xBDu,
        0x1Eu,
        0xE4u,
        0x26u,
        0x05u,
        0x00u,
        0x7Fu,
        0x00u,
        0x00u,
        0x00u,
        0x00u,
      };
      return emit (b, sizeof (b));
    }

    return 0u;
  }

private:
  uint32_t mWidthMm100       = kDefaultSurfaceWidthMm;
  uint32_t mHeightMm100      = kDefaultSurfaceHgtMm;
  uint8_t  mPendingInfoQuery = 0x00u;
  bool     mMtEnabled        = false;
};

struct Mt2OutputFrame {
  uint8_t data[kMt2MaxReportBytes] = {};
  size_t  length                   = 0u;
};

// Stateful PTP -> Apple MT2 frame synthesizer with per-finger lifecycle tracking
// (Start -> Active -> Stop -> Idle) and automatic leashed mouse fallback for RecoveryOS.
class Mt2FrameSynthesizer {
public:
  struct TrackedContact {
    uint8_t ptpId      = 0u;
    uint8_t mtId       = 0u; // 1..15
    int32_t rawX       = 0;
    int32_t rawY       = 0;
    int16_t mtX        = 0;
    int16_t mtY        = 0;
    uint8_t touchMajor = 20u;
    uint8_t touchMinor = 20u;
    uint8_t size       = 10u;
    uint8_t pressure   = 5u;
    bool    active     = false;
  };

  void Reset ()
  {
    mFrameCount    = 0u;
    mFrameExpected = 0u;
    mFrameBtn      = false;
    mPrevCount     = 0u;
    mPrevActive    = false;
    mNextMtId      = 1u;
    mHasBaseNs     = false;
    mBaseNs        = 0ULL;
    mRemX          = 0;
    mRemY          = 0;
  }

  // Processes one raw PTP Input Report (starting with Report ID byte) and writes
  // 0..kMt2MaxFramesPerPtp MT2 input reports into outFrames.
  uint32_t ProcessPtpReport (const PtpDescriptorInfo &ptp, const uint8_t *raw, size_t rawLen, uint64_t nowNs,
                             bool mtEnabled, Mt2OutputFrame outFrames[kMt2MaxFramesPerPtp])
  {
    if (!ptp.valid || (raw == nullptr) || (rawLen < 2u) || (raw[0] != ptp.inputReportId)) {
      return 0u;
    }

    const uint8_t *payload    = raw + 1u;
    size_t         payloadLen = rawLen - 1u;

    uint32_t pktContactCnt =
      ptp.contactCount.present
        ? ExtractBitFieldU32 (payload, payloadLen, ptp.contactCount.bitOff, ptp.contactCount.bitSize)
        : 0u;
    bool physBtn = ptp.button1.present
                     ? (ExtractBitFieldU32 (payload, payloadLen, ptp.button1.bitOff, ptp.button1.bitSize) != 0u)
                     : false;

    if (pktContactCnt > 0u) {
      mFrameCount    = 0u;
      mFrameExpected = pktContactCnt;
      mFrameBtn      = physBtn;
    } else if (mFrameExpected == 0u) {
      mFrameCount    = 0u;
      mFrameExpected = 0u;
      mFrameBtn      = physBtn;
    } else {
      mFrameBtn = mFrameBtn || physBtn;
    }

    int32_t xMin  = ptp.contacts[0].x.logMin;
    int32_t xSpan = ptp.contacts[0].x.logMax - xMin;
    int32_t yMin  = ptp.contacts[0].y.logMin;
    int32_t ySpan = ptp.contacts[0].y.logMax - yMin;
    if (xSpan <= 0) {
      xSpan = 1000;
    }
    if (ySpan <= 0) {
      ySpan = 1000;
    }

    for (uint32_t s = 0u; s < ptp.contactSlots; s++) {
      const PtpContactLayout &cl = ptp.contacts[s];
      if (!cl.tipSwitch.present || !cl.x.present || !cl.y.present) {
        continue;
      }
      bool tip  = (ExtractBitFieldU32 (payload, payloadLen, cl.tipSwitch.bitOff, cl.tipSwitch.bitSize) != 0u);
      bool conf = cl.confidence.present
                    ? (ExtractBitFieldU32 (payload, payloadLen, cl.confidence.bitOff, cl.confidence.bitSize) != 0u)
                    : true;
      if (!tip || !conf) {
        continue;
      }
      if (mFrameCount < kMaxPtpContacts) {
        TrackedContact &tc = mFrameContacts[mFrameCount++];
        tc.ptpId =
          cl.contactId.present
            ? static_cast<uint8_t> (ExtractBitFieldU32 (payload, payloadLen, cl.contactId.bitOff, cl.contactId.bitSize))
            : static_cast<uint8_t> (s);
        tc.rawX = static_cast<int32_t> (ExtractBitFieldU32 (payload, payloadLen, cl.x.bitOff, cl.x.bitSize));
        tc.rawY = static_cast<int32_t> (ExtractBitFieldU32 (payload, payloadLen, cl.y.bitOff, cl.y.bitSize));
        tc.mtX  = MapCoordX (tc.rawX, xMin, xSpan);
        tc.mtY  = MapCoordY (tc.rawY, yMin, ySpan);

        tc.touchMajor = cl.width.present ? ScaleOptionalByte (payload, payloadLen, cl.width, 20u) : 20u;
        tc.touchMinor = cl.height.present ? ScaleOptionalByte (payload, payloadLen, cl.height, tc.touchMajor) : 20u;
        tc.size       = static_cast<uint8_t> ((static_cast<uint32_t> (tc.touchMajor) + tc.touchMinor) / 4u);
        if (tc.size < 4u) {
          tc.size = 10u;
        }
        tc.pressure = cl.pressure.present ? ScaleOptionalByte (payload, payloadLen, cl.pressure, 5u) : 5u;
        tc.active   = true;
      }
    }

    if ((mFrameExpected > 0u) && (mFrameCount < mFrameExpected) && (pktContactCnt > ptp.contactSlots)) {
      return 0u;
    }

    uint32_t curCount = mFrameCount;
    bool     curBtn   = mFrameBtn;
    mFrameExpected    = 0u;
    mFrameCount       = 0u;

    if (!mHasBaseNs) {
      mHasBaseNs = true;
      mBaseNs    = nowNs;
    }
    uint32_t tsMs = (nowNs >= mBaseNs) ? static_cast<uint32_t> (((nowNs - mBaseNs) / 1000000ULL) & 0x1FFFFFu) : 0u;

    // Assign stable MT2 IDs (1..15) by matching ptpId against previous frame.
    bool prevMatched[kMaxPtpContacts] = {};
    for (uint32_t i = 0u; i < curCount; i++) {
      int prevIdx = FindPrevByPtpId (mFrameContacts[i].ptpId);
      if (prevIdx >= 0) {
        mFrameContacts[i].mtId = mPrevContacts[prevIdx].mtId;
        prevMatched[prevIdx]   = true;
      } else {
        mFrameContacts[i].mtId = AllocateMtId ();
      }
    }

    // Compute fallback mouse deltas for leashed/RecoveryOS mode (zeroed once MT is enabled).
    int8_t fbDx = 0;
    int8_t fbDy = 0;
    if (!mtEnabled && (curCount == 1u) && (mPrevCount == 1u)) {
      int prevIdx = FindPrevByPtpId (mFrameContacts[0].ptpId);
      if (prevIdx >= 0) {
        int32_t rawDx = mFrameContacts[0].rawX - mPrevContacts[prevIdx].rawX;
        int32_t rawDy = mFrameContacts[0].rawY - mPrevContacts[prevIdx].rawY;
        if ((rawDx > -(xSpan / 4)) && (rawDx < (xSpan / 4)) && (rawDy > -(ySpan / 4)) && (rawDy < (ySpan / 4))) {
          int32_t accX = (rawDx * 900) + mRemX;
          int32_t dx   = accX / xSpan;
          mRemX        = accX - (dx * xSpan);

          int32_t scaleY = static_cast<int32_t> ((900ULL * static_cast<uint64_t> (ptp.surfaceHeightMm100)) /
                                                 static_cast<uint64_t> (ptp.surfaceWidthMm100));
          if (scaleY <= 0) {
            scaleY = 600;
          }
          int32_t accY = (rawDy * scaleY) + mRemY;
          int32_t dy   = accY / ySpan;
          mRemY        = accY - (dy * ySpan);

          fbDx = ClampI8 (dx);
          fbDy = ClampI8 (dy);
        }
      }
    } else if (curCount == 0u) {
      mRemX = 0;
      mRemY = 0;
    }

    // Build MT2 finger list: active contacts + stop events for contacts lifted on this frame.
    Mt2FingerFields outFingers[kMt2MaxFingers];
    uint32_t        outFingerCount = 0u;

    for (uint32_t i = 0u; (i < curCount) && (outFingerCount < kMt2MaxFingers); i++) {
      const TrackedContact &tc      = mFrameContacts[i];
      bool                  wasDown = (FindPrevByPtpId (tc.ptpId) >= 0);

      Mt2FingerFields &ff = outFingers[outFingerCount++];
      ff.x                = tc.mtX;
      ff.y                = tc.mtY;
      ff.finger           = kMt2FingerIndex;
      ff.state            = wasDown ? kMt2StateActive : kMt2StateStart;
      ff.touchMajor       = tc.touchMajor;
      ff.touchMinor       = tc.touchMinor;
      ff.size             = tc.size;
      ff.pressure         = curBtn ? static_cast<uint8_t> (120u) : tc.pressure;
      ff.identifier       = tc.mtId;
      ff.angle            = 4u;
    }

    for (uint32_t i = 0u; (i < mPrevCount) && (outFingerCount < kMt2MaxFingers); i++) {
      if (prevMatched[i]) {
        continue;
      }
      const TrackedContact &pc = mPrevContacts[i];
      Mt2FingerFields      &ff = outFingers[outFingerCount++];
      ff.x                     = pc.mtX;
      ff.y                     = pc.mtY;
      ff.finger                = kMt2FingerIndex;
      ff.state                 = kMt2StateStop;
      ff.touchMajor            = 0u;
      ff.touchMinor            = 0u;
      ff.size                  = 0u;
      ff.pressure              = 0u;
      ff.identifier            = pc.mtId;
      ff.angle                 = 4u;
    }

    bool     anyActive = (curCount > 0u) || curBtn;
    uint32_t emitted   = 0u;
    uint8_t  btnMask   = curBtn ? 0x01u : 0x00u;

    // Emit primary frame (contains active contacts and/or Stop transitions for lifted contacts).
    if (anyActive || (outFingerCount > 0u) || mPrevActive) {
      EmitFrame (outFrames[emitted++], btnMask, fbDx, fbDy, anyActive, tsMs, outFingers, outFingerCount);
    }

    // When all touches and physical button have released after an active session, emit a
    // clean idle terminator sequence so MultitouchSupport completes tap/gesture state cleanly.
    if (!anyActive && mPrevActive) {
      if ((outFingerCount > 0u) && (emitted < kMt2MaxFramesPerPtp)) {
        for (uint32_t i = 0u; i < outFingerCount; i++) {
          outFingers[i].finger = kMt2FingerUndefined;
          outFingers[i].state  = kMt2StateInactive;
        }
        EmitFrame (outFrames[emitted++], 0u, 0, 0, false, (tsMs + 8u) & 0x1FFFFFu, outFingers, outFingerCount);
      }
      if (emitted < kMt2MaxFramesPerPtp) {
        EmitFrame (outFrames[emitted++], 0u, 0, 0, false, (tsMs + 16u) & 0x1FFFFFu, nullptr, 0u);
      }
    }

    // Save current active contacts for next frame.
    mPrevCount  = curCount;
    mPrevActive = anyActive;
    for (uint32_t i = 0u; i < curCount; i++) {
      mPrevContacts[i] = mFrameContacts[i];
    }

    return emitted;
  }

private:
  static int8_t ClampI8 (int32_t v)
  {
    if (v < -127) {
      return -127;
    }
    if (v > 127) {
      return 127;
    }
    return static_cast<int8_t> (v);
  }

  static int16_t MapCoordX (int32_t rawX, int32_t xMin, int32_t xSpan)
  {
    int64_t rel = static_cast<int64_t> (rawX) - static_cast<int64_t> (xMin);
    if (rel < 0) {
      rel = 0;
    }
    if (rel > xSpan) {
      rel = xSpan;
    }
    int64_t scaled = (rel * kMt2SpanX) / xSpan;
    return static_cast<int16_t> (scaled - (kMt2SpanX / 2));
  }

  static int16_t MapCoordY (int32_t rawY, int32_t yMin, int32_t ySpan)
  {
    int64_t rel = static_cast<int64_t> (rawY) - static_cast<int64_t> (yMin);
    if (rel < 0) {
      rel = 0;
    }
    if (rel > ySpan) {
      rel = ySpan;
    }
    int64_t scaled = (rel * kMt2SpanY) / ySpan;
    // Invert Y axis: PTP origin is top-left, Apple MT2 origin is bottom-left.
    return static_cast<int16_t> (-((scaled) - (kMt2SpanY / 2)));
  }

  static uint8_t ScaleOptionalByte (const uint8_t *payload, size_t payloadLen, const PtpBitField &f, uint8_t fallback)
  {
    uint32_t raw  = ExtractBitFieldU32 (payload, payloadLen, f.bitOff, f.bitSize);
    int32_t  span = f.logMax - f.logMin;
    if (span <= 0) {
      return (raw > 255u) ? 255u : ((raw == 0u) ? fallback : static_cast<uint8_t> (raw));
    }
    int64_t rel = static_cast<int64_t> (raw) - static_cast<int64_t> (f.logMin);
    if (rel <= 0) {
      return fallback;
    }
    int64_t scaled = (rel * 255LL) / span;
    if (scaled < 1) {
      scaled = 1;
    }
    if (scaled > 255) {
      scaled = 255;
    }
    return static_cast<uint8_t> (scaled);
  }

  static void EmitFrame (Mt2OutputFrame &dst, uint8_t btn, int8_t fbDx, int8_t fbDy, bool touchActive, uint32_t tsMs,
                         const Mt2FingerFields *fingers, uint32_t fingerCount)
  {
    if (fingerCount > kMt2MaxFingers) {
      fingerCount = kMt2MaxFingers;
    }
    PackMt2Header (btn, fbDx, fbDy, touchActive, tsMs, dst.data);
    for (uint32_t i = 0u; i < fingerCount; i++) {
      PackMt2Finger (fingers[i], dst.data + kMt2HeaderBytes + (i * kMt2FingerBytes));
    }
    dst.length = kMt2HeaderBytes + (fingerCount * kMt2FingerBytes);
  }

  int FindPrevByPtpId (uint8_t ptpId) const
  {
    for (uint32_t i = 0u; i < mPrevCount; i++) {
      if (mPrevContacts[i].ptpId == ptpId) {
        return static_cast<int> (i);
      }
    }
    return -1;
  }

  bool IsMtIdInUse (uint8_t mtId) const
  {
    for (uint32_t i = 0u; i < mPrevCount; i++) {
      if (mPrevContacts[i].mtId == mtId) {
        return true;
      }
    }
    for (uint32_t i = 0u; i < mFrameCount; i++) {
      if (mFrameContacts[i].mtId == mtId) {
        return true;
      }
    }
    return false;
  }

  uint8_t AllocateMtId ()
  {
    for (uint32_t tries = 0u; tries < 15u; tries++) {
      uint8_t cand = mNextMtId;
      mNextMtId    = (mNextMtId >= 15u) ? 1u : static_cast<uint8_t> (mNextMtId + 1u);
      if (!IsMtIdInUse (cand)) {
        return cand;
      }
    }
    return 1u;
  }

  TrackedContact mFrameContacts[kMaxPtpContacts];
  uint32_t       mFrameCount    = 0u;
  uint32_t       mFrameExpected = 0u;
  bool           mFrameBtn      = false;

  TrackedContact mPrevContacts[kMaxPtpContacts];
  uint32_t       mPrevCount  = 0u;
  bool           mPrevActive = false;
  uint8_t        mNextMtId   = 1u;

  bool     mHasBaseNs = false;
  uint64_t mBaseNs    = 0ULL;
  int32_t  mRemX      = 0;
  int32_t  mRemY      = 0;
};

} // namespace ac_mt
