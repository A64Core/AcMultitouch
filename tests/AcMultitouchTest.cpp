/*
 * Copyright (c) 2026, A64Core Contributors. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <cassert>
#include <cstdio>
#include <cstring>

#include "AcMultitouchCore.hpp"

using namespace ac_mt;

static void
UnpackMt2Finger (const uint8_t in[kMt2FingerBytes], int16_t *outX, int16_t *outY, uint8_t *outFinger, uint8_t *outState,
                 uint8_t *outId, uint8_t *outPressure)
{
  uint32_t w0 = ReadLe32 (in);
  int32_t  x  = static_cast<int32_t> (w0 & 0x1FFFu);
  if ((x & 0x1000) != 0) {
    x -= 0x2000;
  }
  int32_t y = static_cast<int32_t> ((w0 >> 13) & 0x1FFFu);
  if ((y & 0x1000) != 0) {
    y -= 0x2000;
  }
  *outX        = static_cast<int16_t> (x);
  *outY        = static_cast<int16_t> (y);
  *outFinger   = static_cast<uint8_t> ((w0 >> 26) & 0x07u);
  *outState    = static_cast<uint8_t> ((w0 >> 29) & 0x07u);
  *outPressure = in[7];
  *outId       = static_cast<uint8_t> (in[8] & 0x0Fu);
}

static void
TestPhysicalDimensionConversion ()
{
  // SI Linear (cm), Unit Exponent = -2 -> 0.01 cm = 0.1 mm per count.
  // 1050 counts = 105.00 mm = 10500 (in 0.01 mm).
  PtpBitField fSi = {};
  fSi.present     = true;
  fSi.physMin     = 0;
  fSi.physMax     = 1050;
  fSi.unit        = 0x11u;
  fSi.unitExp     = -2;
  assert (ComputePhysicalMm100 (fSi) == 10500u);

  // English Linear (inch), Unit Exponent = -2 -> 0.01 inch = 0.254 mm per count.
  // 400 counts = 101.60 mm = 10160 (in 0.01 mm).
  PtpBitField fIn = {};
  fIn.present     = true;
  fIn.physMin     = 0;
  fIn.physMax     = 400;
  fIn.unit        = 0x13u;
  fIn.unitExp     = -2;
  assert (ComputePhysicalMm100 (fIn) == 10160u);

  // Unitless physical range -> returns 0 (caller uses aspect-ratio fallback).
  PtpBitField fNone = {};
  fNone.present     = true;
  fNone.physMin     = 0;
  fNone.physMax     = 100;
  fNone.unit        = 0u;
  assert (ComputePhysicalMm100 (fNone) == 0u);
}

static void
TestPtpDescriptorAndStripping ()
{
  // Synthetic composite HID descriptor: Keyboard (ID=1) + 2-slot PTP Touchpad (ID=4, SI cm exp=-2) + Config (ID=5,6)
  // clang-format off
  const uint8_t synthDesc[] = {
    // Keyboard collection (ID 1)
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75,
    0x01, 0x95, 0x08, 0x81, 0x02, 0xC0,
    // PTP Touchpad collection (0x0D:0x05, ID 4)
    0x05, 0x0D, 0x09, 0x05, 0xA1, 0x01, 0x85, 0x04,
    // Contact 0 (Finger 0x0D:0x22)
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02, 0x15, 0x00, 0x25, 0x01, 0x09, 0x47, 0x09, 0x42, 0x95, 0x02, 0x75, 0x01, 0x81,
    0x02, 0x95, 0x01, 0x75, 0x04, 0x25, 0x08, 0x09, 0x51, 0x81, 0x02, 0x75, 0x01, 0x95, 0x02, 0x81, 0x03, 0x05, 0x01,
    0x55, 0x0E, 0x65, 0x11, // Unit Exponent (-2), Unit (SI Linear cm)
    0x26, 0xE8, 0x03, 0x75, 0x10, 0x09, 0x30, 0x35, 0x00, 0x46, 0x20, 0x04, 0x95, 0x01, 0x81, 0x02, // X: phys 0..1056 (105.60mm)
    0x26, 0xF4, 0x01, 0x46, 0x76, 0x02, 0x09, 0x31, 0x81, 0x02,                                     // Y: phys 0..630 (63.00mm)
    0xC0,
    // Contact 1 (Finger 0x0D:0x22)
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02, 0x15, 0x00, 0x25, 0x01, 0x09, 0x47, 0x09, 0x42, 0x95, 0x02, 0x75, 0x01, 0x81,
    0x02, 0x95, 0x01, 0x75, 0x04, 0x25, 0x08, 0x09, 0x51, 0x81, 0x02, 0x75, 0x01, 0x95, 0x02, 0x81, 0x03, 0x05, 0x01,
    0x26, 0xE8, 0x03, 0x75, 0x10, 0x09, 0x30, 0x35, 0x00, 0x46, 0x20, 0x04, 0x95, 0x01, 0x81, 0x02, 0x26, 0xF4, 0x01,
    0x46, 0x76, 0x02, 0x09, 0x31, 0x81, 0x02, 0xC0,
    // ContactCount (0x54, 8b) + Button1 (0x09:0x01, 1b + 7b pad)
    0x05, 0x0D, 0x09, 0x54, 0x25, 0x7F, 0x95, 0x01, 0x75, 0x08, 0x81, 0x02, 0x05, 0x09, 0x09, 0x01, 0x25, 0x01, 0x75,
    0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x07, 0x81, 0x03, 0xC0,
    // PTP Config collection (0x0D:0x0E, Feature IDs 5 & 6)
    0x05, 0x0D, 0x09, 0x0E, 0xA1, 0x01, 0x85, 0x05, 0x09, 0x22, 0xA1, 0x02, 0x09, 0x52, 0x15, 0x00, 0x25, 0x0A, 0x75,
    0x08, 0x95, 0x01, 0xB1, 0x02, 0xC0, 0x09, 0x22, 0xA1, 0x00, 0x85, 0x06, 0x09, 0x57, 0x09, 0x58, 0x75, 0x01, 0x95,
    0x02, 0x25, 0x01, 0xB1, 0x02, 0x95, 0x06, 0xB1, 0x03, 0xC0, 0xC0,
  };
  // clang-format on

  PtpDescriptorInfo ptp = {};
  assert (ParsePtpDescriptor (synthDesc, sizeof (synthDesc), &ptp));
  assert (ptp.valid);
  assert (ptp.inputReportId == 4u);
  assert (ptp.contactSlots == 2u);
  assert (ptp.surfaceWidthMm100 == 10560u);
  assert (ptp.surfaceHeightMm100 == 6300u);
  assert (ptp.hasInputMode && ptp.inputModeReportId == 5u);
  assert (ptp.hasSwitchReport && ptp.switchReportId == 6u);
  assert (ptp.stripCount == 2u);

  // Stripping composite descriptor preserves only the 25-byte Keyboard collection.
  uint8_t stripped[256] = {};
  size_t  strippedLen   = 0u;
  assert (StripPtpCollections (synthDesc, sizeof (synthDesc), ptp, stripped, sizeof (stripped), &strippedLen));
  assert (strippedLen == 25u);
  PtpDescriptorInfo recheck = {};
  assert (!ParsePtpDescriptor (stripped, strippedLen, &recheck));

  // Stripping a PTP-only descriptor emits a valid non-empty vendor placeholder.
  const uint8_t    *ptpOnly    = synthDesc + 25u;
  size_t            ptpOnlyLen = sizeof (synthDesc) - 25u;
  PtpDescriptorInfo ptp2       = {};
  assert (ParsePtpDescriptor (ptpOnly, ptpOnlyLen, &ptp2));
  assert (StripPtpCollections (ptpOnly, ptpOnlyLen, ptp2, stripped, sizeof (stripped), &strippedLen));
  assert (strippedLen > 0u);
  assert (stripped[0] == 0x06u); // Usage Page (Vendor Defined)
}

static void
TestMt2FeatureResponder ()
{
  Mt2FeatureResponder resp;
  resp.Configure (10560u, 6300u);
  assert (!resp.IsMtEnabled ());

  // Query Report Info for 0x00 (used by BuildAMDWithMTInit)
  uint8_t q0[]     = {0x01u, 0x00u};
  uint8_t out[128] = {};
  resp.HandleSetReport (0x01u, q0, sizeof (q0));
  assert (resp.BuildGetReport (0x01u, out, sizeof (out)) == 5u);
  assert (out[0] == 0x01u && out[1] == 0x00u && out[3] == 0x01u && out[4] == 0x00u);

  // Query Report Info for 0xD9 (must return ReportInfo len=16, not raw 0xD9 payload)
  uint8_t qD9[] = {0x01u, 0xD9u};
  resp.HandleSetReport (0x01u, qD9, sizeof (qD9));
  assert (resp.BuildGetReport (0x01u, out, sizeof (out)) == 5u);
  assert (out[0] == 0x01u && out[1] == 0xD9u && out[3] == 16u && out[4] == 0u);

  // Read 0xD9 surface dimensions
  assert (resp.BuildGetReport (0xD9u, out, sizeof (out)) == 17u);
  assert (out[0] == 0xD9u);
  assert (ReadLe32 (out + 1u) == 10560u);
  assert (ReadLe32 (out + 5u) == 6300u);

  // Read 0xDB aggregate blob
  assert (resp.BuildGetReport (0xDBu, out, sizeof (out)) == 74u);
  assert (out[0] == 0xDBu);

  // Enable MT mode via Feature Report 0x02
  uint8_t enMt[] = {0x02u, 0x01u};
  resp.HandleSetReport (0x02u, enMt, sizeof (enMt));
  assert (resp.IsMtEnabled ());
  assert (resp.BuildGetReport (0x02u, out, sizeof (out)) == 2u);
  assert (out[0] == 0x02u && out[1] == 0x01u);
}

static void
TestMt2SynthesisLifecycle ()
{
  // Synthetic 2-slot PTP descriptor (X: 0..1000, Y: 0..500)
  PtpDescriptorInfo ptp  = {};
  ptp.valid              = true;
  ptp.inputReportId      = 4u;
  ptp.contactSlots       = 2u;
  ptp.surfaceWidthMm100  = 10000u;
  ptp.surfaceHeightMm100 = 5000u;
  for (uint32_t s = 0u; s < 2u; s++) {
    uint16_t base              = static_cast<uint16_t> (s * 40u);
    ptp.contacts[s].confidence = {base, 1u, 0, 1, 0, 0, 0u, 0, true};
    ptp.contacts[s].tipSwitch  = {static_cast<uint16_t> (base + 1u), 1u, 0, 1, 0, 0, 0u, 0, true};
    ptp.contacts[s].contactId  = {static_cast<uint16_t> (base + 2u), 4u, 0, 8, 0, 0, 0u, 0, true};
    ptp.contacts[s].x          = {static_cast<uint16_t> (base + 8u), 16u, 0, 1000, 0, 0, 0u, 0, true};
    ptp.contacts[s].y          = {static_cast<uint16_t> (base + 24u), 16u, 0, 500, 0, 0, 0u, 0, true};
  }
  ptp.contactCount = {80u, 8u, 0, 127, 0, 0, 0u, 0, true};
  ptp.button1      = {88u, 1u, 0, 1, 0, 0, 0u, 0, true};

  auto makePkt = [] (uint8_t pkt[13], bool c0, uint8_t id0, uint16_t x0, uint16_t y0, bool c1, uint8_t id1, uint16_t x1,
                     uint16_t y1, uint8_t cnt, bool btn) {
    std::memset (pkt, 0, 13u);
    pkt[0] = 4u;
    if (c0) {
      pkt[1] = static_cast<uint8_t> (0x03u | ((id0 & 0x0Fu) << 2));
      pkt[2] = static_cast<uint8_t> (x0 & 0xFFu);
      pkt[3] = static_cast<uint8_t> (x0 >> 8);
      pkt[4] = static_cast<uint8_t> (y0 & 0xFFu);
      pkt[5] = static_cast<uint8_t> (y0 >> 8);
    }
    if (c1) {
      pkt[6]  = static_cast<uint8_t> (0x03u | ((id1 & 0x0Fu) << 2));
      pkt[7]  = static_cast<uint8_t> (x1 & 0xFFu);
      pkt[8]  = static_cast<uint8_t> (x1 >> 8);
      pkt[9]  = static_cast<uint8_t> (y1 & 0xFFu);
      pkt[10] = static_cast<uint8_t> (y1 >> 8);
    }
    pkt[11] = cnt;
    pkt[12] = btn ? 1u : 0u;
  };

  Mt2FrameSynthesizer synth;
  synth.Reset ();
  Mt2OutputFrame frames[kMt2MaxFramesPerPtp];
  uint8_t        pkt[13];

  // 1) Touch down at top-left (0, 0) with MT enabled -> mtX=-4067, mtY=+2603, state=Start
  makePkt (pkt, true, 7, 0, 0, false, 0, 0, 0, 1, false);
  uint32_t n = synth.ProcessPtpReport (ptp, pkt, sizeof (pkt), 10000000ULL, true, frames);
  assert (n == 1u);
  assert (frames[0].length == kMt2HeaderBytes + kMt2FingerBytes);
  assert (frames[0].data[0] == 0x02u && frames[0].data[7] == 0x03u && frames[0].data[8] == 0x31u);
  assert (frames[0].data[2] == 0u && frames[0].data[3] == 0u); // Zero fallback mouse deltas when MT active

  int16_t fx, fy;
  uint8_t fType, fState, fId, fPress;
  UnpackMt2Finger (frames[0].data + kMt2HeaderBytes, &fx, &fy, &fType, &fState, &fId, &fPress);
  assert (fx == -(kMt2SpanX / 2));
  assert (fy == (kMt2SpanY / 2));
  assert (fState == kMt2StateStart);
  assert (fId == 1u);

  // 2) Second finger joins + first finger moves to center (500, 250) + physical click
  makePkt (pkt, true, 7, 500, 250, true, 9, 1000, 500, 2, true);
  n = synth.ProcessPtpReport (ptp, pkt, sizeof (pkt), 20000000ULL, true, frames);
  assert (n == 1u);
  assert (frames[0].length == kMt2HeaderBytes + (2u * kMt2FingerBytes));
  assert (frames[0].data[1] == 0x01u); // Button bit

  UnpackMt2Finger (frames[0].data + kMt2HeaderBytes, &fx, &fy, &fType, &fState, &fId, &fPress);
  assert (fx == 0 && fy == 0);
  assert (fState == kMt2StateActive);
  assert (fId == 1u);
  assert (fPress == 120u);

  UnpackMt2Finger (frames[0].data + kMt2HeaderBytes + kMt2FingerBytes, &fx, &fy, &fType, &fState, &fId, &fPress);
  assert (fx == (kMt2SpanX / 2));
  assert (fy == -(kMt2SpanY / 2));
  assert (fState == kMt2StateStart);
  assert (fId == 2u);

  // 3) Finger 9 lifts while finger 7 stays down -> emits Active(id=1) + Stop(id=2)
  makePkt (pkt, true, 7, 500, 250, false, 0, 0, 0, 1, false);
  n = synth.ProcessPtpReport (ptp, pkt, sizeof (pkt), 30000000ULL, true, frames);
  assert (n == 1u);
  assert (frames[0].length == kMt2HeaderBytes + (2u * kMt2FingerBytes));
  UnpackMt2Finger (frames[0].data + kMt2HeaderBytes + kMt2FingerBytes, &fx, &fy, &fType, &fState, &fId, &fPress);
  assert (fState == kMt2StateStop && fId == 2u && fPress == 0u);

  // 4) Last finger lifts -> emits Stop frame + Inactive frame + empty Idle frame
  makePkt (pkt, false, 0, 0, 0, false, 0, 0, 0, 0, false);
  n = synth.ProcessPtpReport (ptp, pkt, sizeof (pkt), 40000000ULL, true, frames);
  assert (n == 3u);
  assert (frames[0].length == kMt2HeaderBytes + kMt2FingerBytes);
  assert (frames[0].data[7] == 0x02u);
  UnpackMt2Finger (frames[0].data + kMt2HeaderBytes, &fx, &fy, &fType, &fState, &fId, &fPress);
  assert (fState == kMt2StateStop && fId == 1u);
  UnpackMt2Finger (frames[1].data + kMt2HeaderBytes, &fx, &fy, &fType, &fState, &fId, &fPress);
  assert (fState == kMt2StateInactive && fType == kMt2FingerUndefined);
  assert (frames[2].length == kMt2HeaderBytes);

  // 5) Leashed fallback mode (RecoveryOS): 1-finger move emits non-zero fallback dx/dy in bytes 2..3
  makePkt (pkt, true, 3, 200, 200, false, 0, 0, 0, 1, false);
  assert (synth.ProcessPtpReport (ptp, pkt, sizeof (pkt), 50000000ULL, false, frames) == 1u);
  makePkt (pkt, true, 3, 260, 230, false, 0, 0, 0, 1, false);
  assert (synth.ProcessPtpReport (ptp, pkt, sizeof (pkt), 60000000ULL, false, frames) == 1u);
  int8_t fbDx = static_cast<int8_t> (frames[0].data[2]);
  int8_t fbDy = static_cast<int8_t> (frames[0].data[3]);
  assert (fbDx > 0 && fbDy > 0);
}

int
main ()
{
  TestPhysicalDimensionConversion ();
  TestPtpDescriptorAndStripping ();
  TestMt2FeatureResponder ();
  TestMt2SynthesisLifecycle ();
  std::printf ("AcMultitouchTest: all synthetic tests passed\n");
  return 0;
}
