/*
 * Copyright (c) 2026, A64Core Contributors. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

// Runtime callPlatformFunction ABI exported by AcMultitouch (service name "AcMultitouch").
// Transport kexts (such as AcUsbHidQuirks or future I2C-HID drivers) use this ABI without
// hard-linking against org.a64core.driver.AcMultitouch.

static constexpr uint32_t    kAcMtApiVersion     = 1u;
static constexpr const char *kAcMtServiceName    = "AcMultitouch";
static constexpr const char *kAcMtFnAttachPtp    = "AcMtAttachPtpDevice";
static constexpr const char *kAcMtFnHandleReport = "AcMtHandlePtpReport";
static constexpr const char *kAcMtFnDetachPtp    = "AcMtDetachPtpDevice";

struct AcMtPtpInitReport {
  uint8_t reportId;
  uint8_t value;
};

struct AcMtPtpAttachRequest {
  uint32_t          version;          // Must be kAcMtApiVersion
  const uint8_t    *rawReportDesc;    // Input: raw HID report descriptor
  size_t            rawReportDescLen; // Input: byte length of rawReportDesc
  uint8_t          *outStrippedDesc;  // Optional Output: descriptor with PTP collections stripped
  size_t            outStrippedCap;   // Input: capacity of outStrippedDesc
  size_t            outStrippedLen;   // Output: written bytes in outStrippedDesc
  AcMtPtpInitReport initReports[2];   // Output: PTP Feature Reports to send after start()
  uint32_t          initReportCount;  // Output: number of valid entries in initReports (0..2)
  uint8_t           inputReportId;    // Output: detected PTP Input Report ID
  uint64_t          outHandle;        // Output: opaque handle for HandleReport/Detach
};
