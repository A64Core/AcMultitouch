/*
 * Copyright (c) 2026, A64Core Contributors. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <string.h>

#include "AcMultitouchApi.hpp"
#include "AcMultitouchCore.hpp"
#include "IOUSBHostHIDBridge.hpp"

namespace {

static constexpr uint32_t kMaxVirtualTrackpads = 4u;
static constexpr size_t   kMaxReportDescBytes  = 16384u;
static constexpr size_t   kMaxRawPtpReport     = 128u;
static constexpr uint32_t kBaseLocationId      = 0x14400000u;

static constexpr uint32_t kHidPageGenericDesktop = 0x01u;
static constexpr uint32_t kHidUsageMouse         = 0x02u;
static constexpr uint32_t kHidPageAppleVendor    = 0xFF00u;
static constexpr uint32_t kHidUsageActuator      = 0x0Du;

} // namespace

// Virtual IOHIDDevice presenting a native Apple Trackpad (0x05AC:0x0281) so macOS's
// built-in AppleMultitouchTrackpadHIDEventDriver and MultitouchSupport.framework attach.
class AcMultitouchTrackpad : public IOHIDDevice {
OSDeclareDefaultStructors (AcMultitouchTrackpad)

  private : ac_mt::PtpDescriptorInfo mPtpInfo {};
  ac_mt::Mt2FeatureResponder mFeature{};
  ac_mt::Mt2FrameSynthesizer mSynth{};
  uint32_t                   mSlotIndex = 0u;
  bool                       mReady     = false;
  IOWorkLoop                *mWorkLoop  = nullptr;
  IOCommandGate             *mGate      = nullptr;
  IOBufferMemoryDescriptor  *mReportBuf = nullptr;
  uint32_t                   mFrameLogN = 0u;

  struct ReportActionCtx {
    const uint8_t *raw;
    size_t         len;
    uint64_t       nowNs;
    bool           consumed;
  };

  IOReturn processPtpReportGated (ReportActionCtx *ctx);
  void     releaseResources ();

public:
  using IOHIDDevice::getReport;
  using IOHIDDevice::setReport;

  bool initWithPtpInfo (const ac_mt::PtpDescriptorInfo &info, uint32_t slotIndex);

  virtual bool     start (IOService *provider) override;
  virtual void     stop (IOService *provider) override;
  virtual void     free () override;
  virtual IOReturn newReportDescriptor (IOMemoryDescriptor **descriptor) const override;
  virtual IOReturn getReport (IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) override;
  virtual IOReturn setReport (IOMemoryDescriptor *report, IOHIDReportType reportType,
                              IOOptionBits options = 0) override;

  virtual OSString *newTransportString () const override;
  virtual OSString *newManufacturerString () const override;
  virtual OSString *newProductString () const override;
  virtual OSString *newSerialNumberString () const override;
  virtual OSNumber *newVendorIDNumber () const override;
  virtual OSNumber *newProductIDNumber () const override;
  virtual OSNumber *newVersionNumber () const override;
  virtual OSNumber *newPrimaryUsagePageNumber () const override;
  virtual OSNumber *newPrimaryUsageNumber () const override;
  virtual OSNumber *newLocationIDNumber () const override;

  IOReturn ingestPtpReport (const uint8_t *raw, size_t len, uint64_t nowNs);
};

OSDefineMetaClassAndStructors (AcMultitouchTrackpad, IOHIDDevice)

  bool AcMultitouchTrackpad::initWithPtpInfo (const ac_mt::PtpDescriptorInfo &info, uint32_t slotIndex)
{
  if (!IOHIDDevice::init (nullptr)) {
    return false;
  }
  mPtpInfo   = info;
  mSlotIndex = slotIndex;
  mFeature.Configure (info.surfaceWidthMm100, info.surfaceHeightMm100);
  mSynth.Reset ();
  return true;
}

bool
AcMultitouchTrackpad::start (IOService *provider)
{
  setProperty ("Built-In", kOSBooleanTrue);
  setProperty ("HIDDefaultBehavior", "");

  mReportBuf = IOBufferMemoryDescriptor::withCapacity (ac_mt::kMt2MaxReportBytes, kIODirectionNone);
  if (mReportBuf == nullptr) {
    IOLog ("AcMultitouchTrackpad: failed to allocate report buffer\n");
    return false;
  }

  mWorkLoop = IOWorkLoop::workLoop ();
  if (mWorkLoop == nullptr) {
    releaseResources ();
    return false;
  }

  mGate = IOCommandGate::commandGate (this);
  if ((mGate == nullptr) || (mWorkLoop->addEventSource (mGate) != kIOReturnSuccess)) {
    releaseResources ();
    return false;
  }

  if (!IOHIDDevice::start (provider)) {
    IOLog ("AcMultitouchTrackpad: IOHIDDevice::start failed\n");
    releaseResources ();
    return false;
  }

  mReady = true;
  IOLog ("AcMultitouchTrackpad: started slot=%u inId=0x%02x slots=%u surface=%u.%02umm x %u.%02umm\n", mSlotIndex,
         mPtpInfo.inputReportId, mPtpInfo.contactSlots, mPtpInfo.surfaceWidthMm100 / 100u,
         mPtpInfo.surfaceWidthMm100 % 100u, mPtpInfo.surfaceHeightMm100 / 100u, mPtpInfo.surfaceHeightMm100 % 100u);
  return true;
}

void
AcMultitouchTrackpad::stop (IOService *provider)
{
  mReady = false;
  releaseResources ();
  IOHIDDevice::stop (provider);
}

void
AcMultitouchTrackpad::free ()
{
  releaseResources ();
  IOHIDDevice::free ();
}

void
AcMultitouchTrackpad::releaseResources ()
{
  if ((mGate != nullptr) && (mWorkLoop != nullptr)) {
    mWorkLoop->removeEventSource (mGate);
  }
  if (mGate != nullptr) {
    mGate->release ();
    mGate = nullptr;
  }
  if (mWorkLoop != nullptr) {
    mWorkLoop->release ();
    mWorkLoop = nullptr;
  }
  if (mReportBuf != nullptr) {
    mReportBuf->release ();
    mReportBuf = nullptr;
  }
}

IOReturn
AcMultitouchTrackpad::newReportDescriptor (IOMemoryDescriptor **descriptor) const
{
  if (descriptor == nullptr) {
    return kIOReturnBadArgument;
  }
  IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::withBytes (
    ac_mt::kMt2ReportDescriptor, sizeof (ac_mt::kMt2ReportDescriptor), kIODirectionNone);
  if (buf == nullptr) {
    return kIOReturnNoMemory;
  }
  *descriptor = buf;
  return kIOReturnSuccess;
}

IOReturn
AcMultitouchTrackpad::setReport (IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options)
{
  if ((reportType == kIOHIDReportTypeFeature) && (report != nullptr)) {
    uint8_t     reportId = static_cast<uint8_t> (options & 0xFFu);
    IOByteCount len      = report->getLength ();
    if ((len >= 1u) && (len <= 64u)) {
      uint8_t buf[64] = {};
      if (report->readBytes (0u, buf, len) == len) {
        bool prevMt = mFeature.IsMtEnabled ();
        mFeature.HandleSetReport (reportId, buf, len);
        if (mFeature.IsMtEnabled () != prevMt) {
          IOLog ("AcMultitouchTrackpad: slot=%u MT mode -> %s\n", mSlotIndex,
                 mFeature.IsMtEnabled () ? "enabled" : "leashed");
        }
      }
    }
  }
  return kIOReturnSuccess;
}

IOReturn
AcMultitouchTrackpad::getReport (IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options)
{
  if ((reportType != kIOHIDReportTypeFeature) || (report == nullptr)) {
    return kIOReturnUnsupported;
  }

  uint8_t reportId  = static_cast<uint8_t> (options & 0xFFu);
  uint8_t resp[128] = {};
  size_t  respLen   = mFeature.BuildGetReport (reportId, resp, sizeof (resp));
  if (respLen == 0u) {
    return kIOReturnUnsupported;
  }

  IOByteCount cap = report->getLength ();
  if (respLen > cap) {
    respLen = cap;
  }
  report->writeBytes (0u, resp, respLen);
  if (IOBufferMemoryDescriptor *bmd = OSDynamicCast (IOBufferMemoryDescriptor, report)) {
    bmd->setLength (respLen);
  }
  return kIOReturnSuccess;
}

OSString *
AcMultitouchTrackpad::newTransportString () const
{
  return OSString::withCString ("I2C");
}

OSString *
AcMultitouchTrackpad::newManufacturerString () const
{
  return OSString::withCString ("Apple Inc.");
}

OSString *
AcMultitouchTrackpad::newProductString () const
{
  return OSString::withCString ("Apple Internal Keyboard / Trackpad");
}

OSString *
AcMultitouchTrackpad::newSerialNumberString () const
{
  return OSString::withCString ("A64Core Multitouch Trackpad");
}

OSNumber *
AcMultitouchTrackpad::newVendorIDNumber () const
{
  return OSNumber::withNumber (ac_mt::kAppleVendorId, 16u);
}

OSNumber *
AcMultitouchTrackpad::newProductIDNumber () const
{
  return OSNumber::withNumber (ac_mt::kAppleTrackpadPid, 32u);
}

OSNumber *
AcMultitouchTrackpad::newVersionNumber () const
{
  return OSNumber::withNumber (ac_mt::kAppleTrackpadVersion, 32u);
}

OSNumber *
AcMultitouchTrackpad::newPrimaryUsagePageNumber () const
{
  return OSNumber::withNumber (kHidPageGenericDesktop, 32u);
}

OSNumber *
AcMultitouchTrackpad::newPrimaryUsageNumber () const
{
  return OSNumber::withNumber (kHidUsageMouse, 32u);
}

OSNumber *
AcMultitouchTrackpad::newLocationIDNumber () const
{
  return OSNumber::withNumber (kBaseLocationId + mSlotIndex, 32u);
}

IOReturn
AcMultitouchTrackpad::processPtpReportGated (ReportActionCtx *ctx)
{
  if (!mReady || (ctx == nullptr) || (ctx->raw == nullptr) || (ctx->len < 2u) || (mReportBuf == nullptr)) {
    return kIOReturnNotReady;
  }
  if (ctx->raw[0] != mPtpInfo.inputReportId) {
    ctx->consumed = false;
    return kIOReturnNotFound;
  }
  ctx->consumed = true;

  ac_mt::Mt2OutputFrame frames[ac_mt::kMt2MaxFramesPerPtp];
  uint32_t count = mSynth.ProcessPtpReport (mPtpInfo, ctx->raw, ctx->len, ctx->nowNs, mFeature.IsMtEnabled (), frames);

  if ((mFrameLogN < 4u) && (count > 0u)) {
    mFrameLogN++;
    IOLog ("AcMultitouchTrackpad: slot=%u ptp->mt2 frame#%u mt=%u len=%u btn=%u active=0x%02x\n", mSlotIndex,
           mFrameLogN, mFeature.IsMtEnabled () ? 1u : 0u, static_cast<unsigned> (frames[0].length), frames[0].data[1],
           frames[0].data[7]);
  }

  uint8_t *dst = static_cast<uint8_t *> (mReportBuf->getBytesNoCopy ());
  if (dst == nullptr) {
    return kIOReturnNoMemory;
  }

  IOReturn lastKr = kIOReturnSuccess;
  for (uint32_t i = 0u; i < count; i++) {
    if ((frames[i].length == 0u) || (frames[i].length > ac_mt::kMt2MaxReportBytes)) {
      continue;
    }
    memcpy (dst, frames[i].data, frames[i].length);
    mReportBuf->setLength (frames[i].length);
    lastKr = handleReport (mReportBuf, kIOHIDReportTypeInput, 0u);
  }
  return lastKr;
}

IOReturn
AcMultitouchTrackpad::ingestPtpReport (const uint8_t *raw, size_t len, uint64_t nowNs)
{
  if (!mReady || (mGate == nullptr)) {
    return kIOReturnNotReady;
  }
  if ((raw == nullptr) || (len < 2u) || (raw[0] != mPtpInfo.inputReportId)) {
    return kIOReturnNotFound;
  }
  if (nowNs == 0ULL) {
    uint64_t absNow = 0ULL;
    clock_get_uptime (&absNow);
    absolutetime_to_nanoseconds (absNow, &nowNs);
  }
  ReportActionCtx ctx = {raw, len, nowNs, false};
  return mGate->runAction (
    OSMemberFunctionCast (IOCommandGate::Action, this, &AcMultitouchTrackpad::processPtpReportGated), &ctx);
}

// ============================================================================
// Companion Virtual Actuator (IOHIDDevice, 0xFF00:0x000D)
// ============================================================================

// Minimal virtual Actuator HID device sharing VendorID/ProductID/LocationID with
// AcMultitouchTrackpad so AppleActuatorHIDEventDriver pairs with it for click handling.
class AcMultitouchActuator : public IOHIDDevice {
OSDeclareDefaultStructors (AcMultitouchActuator)

  private : uint32_t mSlotIndex = 0u;

public:
  using IOHIDDevice::setReport;

  bool initWithSlot (uint32_t slotIndex);

  virtual bool      start (IOService *provider) override;
  virtual IOReturn  newReportDescriptor (IOMemoryDescriptor **descriptor) const override;
  virtual IOReturn  setReport (IOMemoryDescriptor *report, IOHIDReportType reportType,
                               IOOptionBits options = 0) override;
  virtual OSString *newTransportString () const override;
  virtual OSString *newManufacturerString () const override;
  virtual OSString *newProductString () const override;
  virtual OSString *newSerialNumberString () const override;
  virtual OSNumber *newVendorIDNumber () const override;
  virtual OSNumber *newProductIDNumber () const override;
  virtual OSNumber *newVersionNumber () const override;
  virtual OSNumber *newPrimaryUsagePageNumber () const override;
  virtual OSNumber *newPrimaryUsageNumber () const override;
  virtual OSNumber *newLocationIDNumber () const override;
};

OSDefineMetaClassAndStructors (AcMultitouchActuator, IOHIDDevice)

  bool AcMultitouchActuator::initWithSlot (uint32_t slotIndex)
{
  if (!IOHIDDevice::init (nullptr)) {
    return false;
  }
  mSlotIndex = slotIndex;
  return true;
}

bool
AcMultitouchActuator::start (IOService *provider)
{
  setProperty ("Built-In", kOSBooleanTrue);
  setProperty ("HIDDefaultBehavior", "");
  return IOHIDDevice::start (provider);
}

IOReturn
AcMultitouchActuator::newReportDescriptor (IOMemoryDescriptor **descriptor) const
{
  if (descriptor == nullptr) {
    return kIOReturnBadArgument;
  }
  IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::withBytes (
    ac_mt::kMt2ActuatorReportDescriptor, sizeof (ac_mt::kMt2ActuatorReportDescriptor), kIODirectionNone);
  if (buf == nullptr) {
    return kIOReturnNoMemory;
  }
  *descriptor = buf;
  return kIOReturnSuccess;
}

IOReturn
AcMultitouchActuator::setReport (IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options)
{
  return kIOReturnSuccess;
}

OSString *
AcMultitouchActuator::newTransportString () const
{
  return OSString::withCString ("I2C");
}

OSString *
AcMultitouchActuator::newManufacturerString () const
{
  return OSString::withCString ("Apple Inc.");
}

OSString *
AcMultitouchActuator::newProductString () const
{
  return OSString::withCString ("Apple Internal Keyboard / Trackpad");
}

OSString *
AcMultitouchActuator::newSerialNumberString () const
{
  return OSString::withCString ("A64Core Multitouch Actuator");
}

OSNumber *
AcMultitouchActuator::newVendorIDNumber () const
{
  return OSNumber::withNumber (ac_mt::kAppleVendorId, 16u);
}

OSNumber *
AcMultitouchActuator::newProductIDNumber () const
{
  return OSNumber::withNumber (ac_mt::kAppleTrackpadPid, 32u);
}

OSNumber *
AcMultitouchActuator::newVersionNumber () const
{
  return OSNumber::withNumber (ac_mt::kAppleTrackpadVersion, 32u);
}

OSNumber *
AcMultitouchActuator::newPrimaryUsagePageNumber () const
{
  return OSNumber::withNumber (kHidPageAppleVendor, 32u);
}

OSNumber *
AcMultitouchActuator::newPrimaryUsageNumber () const
{
  return OSNumber::withNumber (kHidUsageActuator, 32u);
}

OSNumber *
AcMultitouchActuator::newLocationIDNumber () const
{
  return OSNumber::withNumber (kBaseLocationId + mSlotIndex, 32u);
}

// ============================================================================
// AcMultitouch Hub Service (IOService on IOResources)
// ============================================================================

class AcMultitouch : public IOService {
OSDeclareDefaultStructors (AcMultitouch)

  private : struct TrackpadSlot {
    bool                  inUse    = false;
    uint64_t              handle   = 0ULL;
    AcMultitouchTrackpad *device   = nullptr;
    AcMultitouchActuator *actuator = nullptr;
  };

  IOLock         *mLock       = nullptr;
  const OSSymbol *mAttachSym  = nullptr;
  const OSSymbol *mReportSym  = nullptr;
  const OSSymbol *mDetachSym  = nullptr;
  uint64_t        mNextHandle = 1ULL;
  TrackpadSlot    mSlots[kMaxVirtualTrackpads];

  IOReturn attachPtpDevice (AcMtPtpAttachRequest *req);
  IOReturn handlePtpReport (uint64_t handle, const uint8_t *raw, size_t len, uint64_t nowNs);
  IOReturn detachPtpDevice (uint64_t handle);

public:
  virtual bool     start (IOService *provider) override;
  virtual void     stop (IOService *provider) override;
  virtual void     free () override;
  virtual IOReturn callPlatformFunction (const OSSymbol *functionName, bool waitForFunction, void *param1, void *param2,
                                         void *param3, void *param4) override;
};

OSDefineMetaClassAndStructors (AcMultitouch, IOService)

  bool AcMultitouch::start (IOService *provider)
{
  if (!IOService::start (provider)) {
    return false;
  }

  mLock      = IOLockAlloc ();
  mAttachSym = OSSymbol::withCString (kAcMtFnAttachPtp);
  mReportSym = OSSymbol::withCString (kAcMtFnHandleReport);
  mDetachSym = OSSymbol::withCString (kAcMtFnDetachPtp);
  if ((mLock == nullptr) || (mAttachSym == nullptr) || (mReportSym == nullptr) || (mDetachSym == nullptr)) {
    return false;
  }

  registerService ();
  IOLog ("AcMultitouch: service ready\n");
  return true;
}

void
AcMultitouch::stop (IOService *provider)
{
  if (mLock != nullptr) {
    for (uint32_t i = 0u; i < kMaxVirtualTrackpads; i++) {
      uint64_t h = 0ULL;
      IOLockLock (mLock);
      if (mSlots[i].inUse) {
        h = mSlots[i].handle;
      }
      IOLockUnlock (mLock);
      if (h != 0ULL) {
        (void)detachPtpDevice (h);
      }
    }
  }
  IOService::stop (provider);
}

void
AcMultitouch::free ()
{
  if (mAttachSym != nullptr) {
    mAttachSym->release ();
    mAttachSym = nullptr;
  }
  if (mReportSym != nullptr) {
    mReportSym->release ();
    mReportSym = nullptr;
  }
  if (mDetachSym != nullptr) {
    mDetachSym->release ();
    mDetachSym = nullptr;
  }
  if (mLock != nullptr) {
    IOLockFree (mLock);
    mLock = nullptr;
  }
  IOService::free ();
}

IOReturn
AcMultitouch::attachPtpDevice (AcMtPtpAttachRequest *req)
{
  if ((req == nullptr) || (req->version != kAcMtApiVersion) || (req->rawReportDesc == nullptr) ||
      (req->rawReportDescLen == 0u) || (req->rawReportDescLen > kMaxReportDescBytes)) {
    return kIOReturnBadArgument;
  }

  ac_mt::PtpDescriptorInfo ptp = {};
  if (!ac_mt::ParsePtpDescriptor (req->rawReportDesc, req->rawReportDescLen, &ptp) || !ptp.valid) {
    return kIOReturnNotFound;
  }

  req->outStrippedLen  = 0u;
  req->initReportCount = 0u;
  req->inputReportId   = ptp.inputReportId;
  req->outHandle       = 0ULL;

  if ((req->outStrippedDesc != nullptr) && (req->outStrippedCap > 0u)) {
    if (!ac_mt::StripPtpCollections (req->rawReportDesc, req->rawReportDescLen, ptp, req->outStrippedDesc,
                                     req->outStrippedCap, &req->outStrippedLen)) {
      return kIOReturnNoSpace;
    }
  }

  if (ptp.hasInputMode) {
    req->initReports[req->initReportCount].reportId = ptp.inputModeReportId;
    req->initReports[req->initReportCount].value    = 0x03u; // Windows Precision Touchpad mode
    req->initReportCount++;
  }
  if (ptp.hasSwitchReport) {
    uint8_t bits = static_cast<uint8_t> ((1u << ptp.surfaceSwitchBit) | (1u << ptp.buttonSwitchBit));
    req->initReports[req->initReportCount].reportId = ptp.switchReportId;
    req->initReports[req->initReportCount].value    = bits;
    req->initReportCount++;
  }

  uint32_t slotIdx = kMaxVirtualTrackpads;
  uint64_t handle  = 0ULL;

  IOLockLock (mLock);
  for (uint32_t i = 0u; i < kMaxVirtualTrackpads; i++) {
    if (!mSlots[i].inUse) {
      slotIdx         = i;
      handle          = mNextHandle++;
      mSlots[i].inUse = true;
      break;
    }
  }
  IOLockUnlock (mLock);

  if (slotIdx >= kMaxVirtualTrackpads) {
    return kIOReturnNoResources;
  }

  AcMultitouchTrackpad *dev = OSTypeAlloc (AcMultitouchTrackpad);
  if ((dev == nullptr) || !dev->initWithPtpInfo (ptp, slotIdx)) {
    if (dev != nullptr) {
      dev->release ();
    }
    IOLockLock (mLock);
    mSlots[slotIdx].inUse = false;
    IOLockUnlock (mLock);
    return kIOReturnNoMemory;
  }

  if (!dev->attach (this)) {
    dev->release ();
    IOLockLock (mLock);
    mSlots[slotIdx].inUse = false;
    IOLockUnlock (mLock);
    return kIOReturnError;
  }

  if (!dev->start (this)) {
    dev->detach (this);
    dev->release ();
    IOLockLock (mLock);
    mSlots[slotIdx].inUse = false;
    IOLockUnlock (mLock);
    return kIOReturnError;
  }

  AcMultitouchActuator *act = OSTypeAlloc (AcMultitouchActuator);
  if ((act == nullptr) || !act->initWithSlot (slotIdx) || !act->attach (this) || !act->start (this)) {
    if (act != nullptr) {
      if (act->getProvider () == this) {
        act->detach (this);
      }
      act->release ();
    }
    dev->terminate (kIOServiceRequired | kIOServiceSynchronous);
    dev->release ();
    IOLockLock (mLock);
    mSlots[slotIdx].inUse = false;
    IOLockUnlock (mLock);
    return kIOReturnError;
  }

  IOLockLock (mLock);
  mSlots[slotIdx].handle   = handle;
  mSlots[slotIdx].device   = dev;
  mSlots[slotIdx].actuator = act;
  IOLockUnlock (mLock);

  req->outHandle = handle;
  return kIOReturnSuccess;
}

IOReturn
AcMultitouch::handlePtpReport (uint64_t handle, const uint8_t *raw, size_t len, uint64_t nowNs)
{
  if ((handle == 0ULL) || (raw == nullptr) || (len < 2u)) {
    return kIOReturnBadArgument;
  }

  AcMultitouchTrackpad *dev = nullptr;
  IOLockLock (mLock);
  for (uint32_t i = 0u; i < kMaxVirtualTrackpads; i++) {
    if (mSlots[i].inUse && (mSlots[i].handle == handle) && (mSlots[i].device != nullptr)) {
      dev = mSlots[i].device;
      dev->retain ();
      break;
    }
  }
  IOLockUnlock (mLock);

  if (dev == nullptr) {
    return kIOReturnNotFound;
  }

  IOReturn kr = dev->ingestPtpReport (raw, len, nowNs);
  dev->release ();
  return kr;
}

IOReturn
AcMultitouch::detachPtpDevice (uint64_t handle)
{
  if (handle == 0ULL) {
    return kIOReturnBadArgument;
  }

  AcMultitouchTrackpad *dev = nullptr;
  AcMultitouchActuator *act = nullptr;
  IOLockLock (mLock);
  for (uint32_t i = 0u; i < kMaxVirtualTrackpads; i++) {
    if (mSlots[i].inUse && (mSlots[i].handle == handle)) {
      dev                = mSlots[i].device;
      act                = mSlots[i].actuator;
      mSlots[i].device   = nullptr;
      mSlots[i].actuator = nullptr;
      mSlots[i].handle   = 0ULL;
      mSlots[i].inUse    = false;
      break;
    }
  }
  IOLockUnlock (mLock);

  if ((dev == nullptr) && (act == nullptr)) {
    return kIOReturnNotFound;
  }

  if (act != nullptr) {
    act->terminate (kIOServiceRequired | kIOServiceSynchronous);
    act->release ();
  }
  if (dev != nullptr) {
    dev->terminate (kIOServiceRequired | kIOServiceSynchronous);
    dev->release ();
  }
  return kIOReturnSuccess;
}

IOReturn
AcMultitouch::callPlatformFunction (const OSSymbol *functionName, bool waitForFunction, void *param1, void *param2,
                                    void *param3, void *param4)
{
  if (functionName != nullptr) {
    if ((functionName == mAttachSym) || functionName->isEqualTo (kAcMtFnAttachPtp)) {
      return attachPtpDevice (reinterpret_cast<AcMtPtpAttachRequest *> (param1));
    }
    if ((functionName == mReportSym) || functionName->isEqualTo (kAcMtFnHandleReport)) {
      return handlePtpReport (static_cast<uint64_t> (reinterpret_cast<uintptr_t> (param1)),
                              reinterpret_cast<const uint8_t *> (param2),
                              static_cast<size_t> (reinterpret_cast<uintptr_t> (param3)),
                              static_cast<uint64_t> (reinterpret_cast<uintptr_t> (param4)));
    }
    if ((functionName == mDetachSym) || functionName->isEqualTo (kAcMtFnDetachPtp)) {
      return detachPtpDevice (static_cast<uint64_t> (reinterpret_cast<uintptr_t> (param1)));
    }
  }
  return IOService::callPlatformFunction (functionName, waitForFunction, param1, param2, param3, param4);
}

// ============================================================================
// Standalone USB PTP Transport (for quirk-free standard USB PTP touchpads)
// ============================================================================

class AcUsbPtpTransport : public IOUSBHostHIDDevice {
OSDeclareDefaultStructors (AcUsbPtpTransport)

  private : mutable IOService *mMtService = nullptr;
  mutable uint64_t          mMtHandle     = 0ULL;
  mutable AcMtPtpInitReport mInitReports[2]{};
  mutable uint32_t          mInitReportCount = 0u;
  mutable uint8_t           mPtpInputId      = 0u;

  void detachMultitouch ();

public:
  virtual IOService *probe (IOService *provider, SInt32 *score) override;
  virtual bool       start (IOService *provider) override;
  virtual void       stop (IOService *provider) override;
  virtual void       free () override;
  virtual IOReturn   newReportDescriptor (IOMemoryDescriptor **descriptor) const override;
  virtual IOReturn   handleReport (IOMemoryDescriptor *report, IOHIDReportType reportType = kIOHIDReportTypeInput,
                                   IOOptionBits options = 0) override;
};

OSDefineMetaClassAndStructors (AcUsbPtpTransport, IOUSBHostHIDDevice)

  IOService *AcUsbPtpTransport::probe (IOService *provider, SInt32 *score)
{
  if (provider == nullptr) {
    return nullptr;
  }
  // Only consider non-boot HID interfaces (bInterfaceProtocol == 0); boot keyboards (1) and
  // boot mice (2) stay on Apple's default IOUSBHostHIDDevice. Devices requiring USB quirks
  // are claimed at higher probe score (9999) by AcUsbHidQuirks.
  OSNumber *proto = OSDynamicCast (OSNumber, provider->getProperty ("bInterfaceProtocol"));
  if ((proto != nullptr) && (proto->unsigned32BitValue () != 0u)) {
    return nullptr;
  }
  return IOUSBHostHIDDevice::probe (provider, score);
}

bool
AcUsbPtpTransport::start (IOService *provider)
{
  if (!IOUSBHostHIDDevice::start (provider)) {
    return false;
  }

  for (uint32_t i = 0u; i < mInitReportCount; i++) {
    uint8_t                   payload[2] = {mInitReports[i].reportId, mInitReports[i].value};
    IOBufferMemoryDescriptor *md = IOBufferMemoryDescriptor::withBytes (payload, sizeof (payload), kIODirectionOut);
    if (md != nullptr) {
      (void)IOUSBHostHIDDevice::setReport (md, kIOHIDReportTypeFeature, mInitReports[i].reportId);
      md->release ();
    }
  }
  return true;
}

void
AcUsbPtpTransport::detachMultitouch ()
{
  if ((mMtService != nullptr) && (mMtHandle != 0ULL)) {
    (void)mMtService->callPlatformFunction (kAcMtFnDetachPtp, false,
                                            reinterpret_cast<void *> (static_cast<uintptr_t> (mMtHandle)), nullptr,
                                            nullptr, nullptr);
  }
  mMtHandle        = 0ULL;
  mInitReportCount = 0u;
  mPtpInputId      = 0u;
  if (mMtService != nullptr) {
    mMtService->release ();
    mMtService = nullptr;
  }
}

void
AcUsbPtpTransport::stop (IOService *provider)
{
  detachMultitouch ();
  IOUSBHostHIDDevice::stop (provider);
}

void
AcUsbPtpTransport::free ()
{
  detachMultitouch ();
  IOUSBHostHIDDevice::free ();
}

IOReturn
AcUsbPtpTransport::newReportDescriptor (IOMemoryDescriptor **descriptor) const
{
  IOReturn kr = IOUSBHostHIDDevice::newReportDescriptor (descriptor);
  if ((kr != kIOReturnSuccess) || (descriptor == nullptr) || (*descriptor == nullptr)) {
    return kr;
  }

  IOByteCount rawLen = (*descriptor)->getLength ();
  if ((rawLen == 0u) || (rawLen > kMaxReportDescBytes)) {
    return kr;
  }

  uint8_t *rawBuf = static_cast<uint8_t *> (IOMallocData (rawLen));
  if (rawBuf == nullptr) {
    return kr;
  }

  if ((*descriptor)->readBytes (0u, rawBuf, rawLen) != rawLen) {
    IOFreeData (rawBuf, rawLen);
    return kr;
  }

  // Quick check: do nothing if this HID interface does not contain a PTP collection.
  ac_mt::PtpDescriptorInfo probeInfo = {};
  if (!ac_mt::ParsePtpDescriptor (rawBuf, rawLen, &probeInfo) || !probeInfo.valid) {
    IOFreeData (rawBuf, rawLen);
    return kr;
  }

  OSDictionary *match = IOService::serviceMatching (kAcMtServiceName);
  IOService    *mtSvc = nullptr;
  if (match != nullptr) {
    mtSvc = IOService::waitForMatchingService (match, 2000000000ULL);
    match->release ();
  }
  if (mtSvc == nullptr) {
    IOFreeData (rawBuf, rawLen);
    return kr;
  }

  size_t   outCap = rawLen + 64u;
  uint8_t *outBuf = static_cast<uint8_t *> (IOMallocData (outCap));
  if (outBuf == nullptr) {
    mtSvc->release ();
    IOFreeData (rawBuf, rawLen);
    return kr;
  }

  AcMtPtpAttachRequest req = {};
  req.version              = kAcMtApiVersion;
  req.rawReportDesc        = rawBuf;
  req.rawReportDescLen     = rawLen;
  req.outStrippedDesc      = outBuf;
  req.outStrippedCap       = outCap;

  IOReturn attachKr = mtSvc->callPlatformFunction (kAcMtFnAttachPtp, true, &req, nullptr, nullptr, nullptr);
  if ((attachKr == kIOReturnSuccess) && (req.outHandle != 0ULL) && (req.outStrippedLen > 0u)) {
    IOBufferMemoryDescriptor *stripped =
      IOBufferMemoryDescriptor::withBytes (outBuf, req.outStrippedLen, kIODirectionNone);
    if (stripped != nullptr) {
      (*descriptor)->release ();
      *descriptor      = stripped;
      mMtService       = mtSvc;
      mMtHandle        = req.outHandle;
      mPtpInputId      = req.inputReportId;
      mInitReportCount = req.initReportCount;
      for (uint32_t i = 0u; i < mInitReportCount; i++) {
        mInitReports[i] = req.initReports[i];
      }
      mtSvc = nullptr; // Ownership transferred to mMtService
    } else {
      (void)mtSvc->callPlatformFunction (kAcMtFnDetachPtp, false,
                                         reinterpret_cast<void *> (static_cast<uintptr_t> (req.outHandle)), nullptr,
                                         nullptr, nullptr);
    }
  }

  if (mtSvc != nullptr) {
    mtSvc->release ();
  }
  IOFreeData (outBuf, outCap);
  IOFreeData (rawBuf, rawLen);
  return kr;
}

IOReturn
AcUsbPtpTransport::handleReport (IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options)
{
  if ((mMtService != nullptr) && (mMtHandle != 0ULL) && (reportType == kIOHIDReportTypeInput) && (report != nullptr)) {
    IOByteCount rawLen = report->getLength ();
    if ((rawLen >= 2u) && (rawLen <= kMaxRawPtpReport)) {
      uint8_t raw[kMaxRawPtpReport];
      if ((report->readBytes (0u, raw, rawLen) == rawLen) && (raw[0] == mPtpInputId)) {
        return mMtService->callPlatformFunction (kAcMtFnHandleReport, false,
                                                 reinterpret_cast<void *> (static_cast<uintptr_t> (mMtHandle)), raw,
                                                 reinterpret_cast<void *> (static_cast<uintptr_t> (rawLen)), nullptr);
      }
    }
  }
  return IOUSBHostHIDDevice::handleReport (report, reportType, options);
}
