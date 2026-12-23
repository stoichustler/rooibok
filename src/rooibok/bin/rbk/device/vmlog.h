// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_BIN_RBK_DEVICE_VMLOG_H_
#define SRC_ROOIBOK_BIN_RBK_DEVICE_VMLOG_H_

#include <lib/zx/vmar.h>
#include <lib/zx/vmo.h>
#include <zircon/types.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

#include "src/rooibok/bin/rbk/vmid.h"
#include "src/rooibok/bin/vmm/platform_device.h"

class Guest;

// Persist guest boot lines to syslog and /data/vm_uos.log or /data/vm_aibox.log.
class VmlogStore {
 public:
  VmlogStore() = default;
  ~VmlogStore();

  zx_status_t Initialize(GuestKind kind);
  void WriteLog(const char* log, size_t len);
  void Shutdown();

 private:
  static constexpr size_t kLineBufferSize = 200;
  static constexpr size_t kPrefixBufferSize = kLineBufferSize + 32;
  static constexpr int kMaxFileBackups = 5;
  static constexpr uint64_t kMaxFileSize = 2 * 1024 * 1024;
  static constexpr uint32_t kSyncPeriodSec = 3;
  static constexpr size_t kSyncThresholdBytes = 4096;
  static constexpr size_t kFilenameMaxLen = 256;

  static bool IsFile(const char* path);
  static int64_t FileSize(const char* path);
  static void SyncFile(FILE* fp);
  static void CloseFile(FILE* fp);
  static FILE* OpenLogFile(const char* path);
  static void RenameFile(const char* old_path, const char* new_path);
  static void RemoveFile(const char* path);
  static zx_status_t RotateOnOpen(const std::string& base_filename);

  void WriteFileLocked(const char* log, int len);
  void CheckSizeAndRotateLocked();
  void SyncLoop();

  std::mutex lock_;
  char prefix_buf_[kPrefixBufferSize] = {};
  int32_t vmid_ = -1;
  std::thread sync_thread_;
  FILE* log_fp_ = nullptr;
  std::string log_file_;
  std::atomic<bool> shutdown_{false};
  std::atomic<uint64_t> dirty_bytes_{0};
};

// Ring buffer with one guest producer and one host consumer.
struct __attribute__((packed)) VmlogRb {
  volatile uint32_t alloc;
  volatile uint32_t put;
  uint32_t sz;
  volatile char data[];
};

class Vmlog : public PlatformDevice {
 public:
  explicit Vmlog(GuestKind kind, VmlogStore* store);
  ~Vmlog() override;

  zx_status_t Initialize(Guest* guest);
  zx_status_t Start();
  void Shutdown();
  void Notify();

  // |PlatformDevice|
  zx_status_t ConfigureDtb(void* dtb) const override;

 private:
  enum class DumpState : uint8_t {
    kIdle,
    kDumping,
  };

  static constexpr size_t kLineBufferSize = 200;
  static constexpr uint64_t kBufferSize = kVmlogBufferSize;
  static constexpr size_t kDtbBufferSize = 8192;

  static bool IsPowerOf2(uint64_t n);
  static uint32_t U32Add(uint32_t a, uint32_t b);
  static uint32_t U32Sub(uint32_t a, uint32_t b);

  const char* DtbNodePath() const;

  void Enable();
  void Disable();
  int ReadLine(VmlogRb* log, uint32_t put, uint32_t get);
  zx_status_t DumpLogs();
  void Loop();
  zx_status_t AddNode(void* dtb) const;

  GuestKind kind_;
  VmlogStore* store_ = nullptr;
  zx_gpaddr_t gpa_ = 0;
  zx::vmo vmo_;
  zx_vaddr_t mapped_ = 0;
  VmlogRb* log_ = nullptr;
  uint32_t get_ = 0;
  uint32_t last_mark_ = 0;
  char line_buffer_[kLineBufferSize] = {};
  std::mutex lock_;
  std::atomic<bool> enabled_{false};
  std::atomic<bool> shutdown_{false};
  std::atomic<DumpState> dump_state_{DumpState::kIdle};
  std::thread thread_;
};

#endif  // SRC_ROOIBOK_BIN_RBK_DEVICE_VMLOG_H_
