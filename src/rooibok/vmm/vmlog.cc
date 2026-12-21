// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/vmm/vmlog.h"

#include <fcntl.h>
#include <lib/syslog/cpp/macros.h>
#include <lib/zx/vmar.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zircon/syscalls.h>
#include <zircon/time.h>

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "src/virtualization/bin/vmm/guest.h"
#include "src/virtualization/bin/vmm/sysinfo.h"

__BEGIN_CDECLS
#include <libfdt.h>
__END_CDECLS

namespace {

#define check_status(ret, property_name)                                              \
  {                                                                                   \
    if ((ret) < 0) {                                                                  \
      FX_LOGS(ERROR) << "Device tree operation failed at \"" << (property_name)       \
                     << "\", error code is " << (ret);                                \
      return ZX_ERR_BAD_STATE;                                                        \
    }                                                                                 \
  }

int fdt_setprop_cells_u64(void* dtb, int offset, const char* prop_name, int num_cells, ...) {
  std::vector<uint32_t> cells;
  va_list args;
  va_start(args, num_cells);
  for (int i = 0; i < num_cells; ++i) {
    uint64_t value = va_arg(args, uint64_t);
    uint32_t hi = static_cast<uint32_t>(value >> 32);
    uint32_t low = static_cast<uint32_t>(value & 0xffffffffu);
    cells.push_back(cpu_to_fdt32(hi));
    cells.push_back(cpu_to_fdt32(low));
  }
  va_end(args);
  return fdt_setprop(dtb, offset, prop_name, cells.data(),
                     static_cast<int>(sizeof(uint32_t) * cells.size()));
}

constexpr char kVmlogStorageDir[] = "/data";

std::string ErrnoString(int err) {
  char buf[64];
  snprintf(buf, sizeof(buf), "%s(%d)", strerror(err), err);
  return buf;
}

}  // namespace

bool VmlogStore::IsFile(const char* path) {
  struct stat buf;
  if (stat(path, &buf) != 0) {
    return false;
  }
  return S_ISREG(buf.st_mode);
}

int64_t VmlogStore::FileSize(const char* path) {
  struct stat buf;
  if (stat(path, &buf) != 0 || !S_ISREG(buf.st_mode)) {
    return -1;
  }
  return static_cast<int64_t>(buf.st_size);
}

void VmlogStore::SyncFile(FILE* fp) {
  if (!fp) {
    return;
  }
  fflush(fp);
  if (fsync(fileno(fp)) != 0) {
    FX_LOGS(WARNING) << "vmlog file fsync error: " << ErrnoString(errno);
  }
}

void VmlogStore::CloseFile(FILE* fp) {
  if (!fp) {
    return;
  }
  SyncFile(fp);
  fclose(fp);
}

FILE* VmlogStore::OpenLogFile(const char* path) {
  FILE* fp = fopen(path, "w+");
  if (!fp) {
    FX_LOGS(ERROR) << "Could not open file: " << path << ", " << ErrnoString(errno);
    return nullptr;
  }
  setvbuf(fp, nullptr, _IOFBF, kSyncThresholdBytes);
  return fp;
}

void VmlogStore::RenameFile(const char* old_path, const char* new_path) {
  if (!IsFile(old_path)) {
    return;
  }
  FX_LOGS(INFO) << "rotate vmlog file: " << old_path << " to " << new_path;
  if (rename(old_path, new_path) != 0) {
    FX_LOGS(WARNING) << "rename vmlog file failed: " << old_path << " to " << new_path << ", "
                     << ErrnoString(errno);
    return;
  }
  sync();
}

void VmlogStore::RemoveFile(const char* path) {
  if (!IsFile(path)) {
    return;
  }
  FX_LOGS(INFO) << "remove vmlog file: " << path;
  if (remove(path) != 0) {
    FX_LOGS(WARNING) << "remove vmlog file failed: " << path << ", " << ErrnoString(errno);
    return;
  }
  sync();
}

void VmlogStore::WriteFileLocked(const char* log, int len) {
  if (!log_fp_) {
    return;
  }

  const zx_time_t now = zx_clock_get_monotonic();
  int n = snprintf(prefix_buf_, sizeof(prefix_buf_), "[%05d.%03d][VM:%2d]%.*s\n",
                   static_cast<int>(now / ZX_SEC(1)),
                   static_cast<int>((now / ZX_MSEC(1)) % 1000ULL), vmid_, len, log);
  if (n < 0) {
    FX_LOGS(WARNING) << "snprintf error: " << n;
    return;
  }
  if (n > static_cast<int>(sizeof(prefix_buf_))) {
    n = static_cast<int>(sizeof(prefix_buf_));
  }

  const size_t written = fwrite(prefix_buf_, 1, static_cast<size_t>(n), log_fp_);
  if (written != static_cast<size_t>(n)) {
    FX_LOGS(WARNING) << "vmlog file write error: " << ErrnoString(errno);
  }
  dirty_bytes_.fetch_add(written);
}

void VmlogStore::WriteLog(const char* log, size_t len) {
  std::lock_guard<std::mutex> guard(lock_);
  int n = static_cast<int>(len);
  if (shutdown_.load()) {
    return;
  }
  if (n > static_cast<int>(kLineBufferSize)) {
    n = static_cast<int>(kLineBufferSize);
  }
  while (n > 0 && (log[n - 1] == '\n' || log[n - 1] == '\r')) {
    --n;
  }
  if (n <= 0) {
    return;
  }

  FX_LOGS(INFO) << "[VM " << vmid_ << "] " << std::string_view(log, static_cast<size_t>(n));
  WriteFileLocked(log, n);
  CheckSizeAndRotateLocked();
}

void VmlogStore::CheckSizeAndRotateLocked() {
  if (!log_fp_) {
    return;
  }
  fflush(log_fp_);
  const int64_t file_size = FileSize(log_file_.c_str());
  if (file_size < 0 || file_size <= static_cast<int64_t>(kMaxFileSize)) {
    return;
  }

  FX_LOGS(INFO) << "current vmlog exceeds file size limit, vmlog file:" << log_file_
                << ",size:" << file_size;

  FILE* old_fp = log_fp_;
  log_fp_ = nullptr;
  CloseFile(old_fp);

  char cur_file[kFilenameMaxLen] = {};
  char new_file[kFilenameMaxLen] = {};
  snprintf(cur_file, sizeof(cur_file) - 1, "%s.older", log_file_.c_str());
  RemoveFile(cur_file);
  snprintf(cur_file, sizeof(cur_file) - 1, "%s", log_file_.c_str());
  snprintf(new_file, sizeof(new_file) - 1, "%s.older", log_file_.c_str());
  RenameFile(cur_file, new_file);

  FILE* new_fp = OpenLogFile(log_file_.c_str());
  if (!new_fp) {
    FX_LOGS(ERROR) << "Failed to reopen vmlog file after rotation";
    return;
  }
  log_fp_ = new_fp;
  dirty_bytes_.store(0);
}

void VmlogStore::SyncLoop() {
  while (!shutdown_.load()) {
    zx_nanosleep(zx_deadline_after(ZX_SEC(kSyncPeriodSec)));
    std::lock_guard<std::mutex> guard(lock_);
    if (log_fp_ && dirty_bytes_.load() > 0) {
      dirty_bytes_.store(0);
      SyncFile(log_fp_);
    }
  }

  std::lock_guard<std::mutex> guard(lock_);
  if (log_fp_) {
    dirty_bytes_.store(0);
    SyncFile(log_fp_);
  }
  FX_LOGS(INFO) << "LogFileSyncLoop thread stopped";
}

zx_status_t VmlogStore::RotateOnOpen(const std::string& base_filename) {
  struct stat dir_buf;
  if (stat(kVmlogStorageDir, &dir_buf) != 0) {
    return ZX_OK;
  }

  char old_file[kFilenameMaxLen] = {};
  char new_file[kFilenameMaxLen] = {};

  snprintf(old_file, sizeof(old_file) - 1, "%s.%d", base_filename.c_str(), kMaxFileBackups);
  RemoveFile(old_file);
  snprintf(old_file, sizeof(old_file) - 1, "%s.older.%d", base_filename.c_str(), kMaxFileBackups);
  RemoveFile(old_file);

  for (int i = kMaxFileBackups - 1; i >= 1; --i) {
    snprintf(old_file, sizeof(old_file) - 1, "%s.%d", base_filename.c_str(), i);
    snprintf(new_file, sizeof(new_file) - 1, "%s.%d", base_filename.c_str(), i + 1);
    RenameFile(old_file, new_file);
    snprintf(old_file, sizeof(old_file) - 1, "%s.older.%d", base_filename.c_str(), i);
    snprintf(new_file, sizeof(new_file) - 1, "%s.older.%d", base_filename.c_str(), i + 1);
    RenameFile(old_file, new_file);
  }

  snprintf(old_file, sizeof(old_file) - 1, "%s", base_filename.c_str());
  snprintf(new_file, sizeof(new_file) - 1, "%s.1", base_filename.c_str());
  RenameFile(old_file, new_file);
  snprintf(old_file, sizeof(old_file) - 1, "%s.older", base_filename.c_str());
  snprintf(new_file, sizeof(new_file) - 1, "%s.older.1", base_filename.c_str());
  RenameFile(old_file, new_file);
  sync();
  return ZX_OK;
}

zx_status_t VmlogStore::Initialize(GuestKind kind) {
  vmid_ = Vmid(kind);
  shutdown_.store(false);
  FX_LOGS(INFO) << "vmlog store syslog only guest=" << GuestKindName(kind);
  return ZX_OK;
}

void VmlogStore::Shutdown() {
  if (shutdown_.exchange(true)) {
    return;
  }
  if (sync_thread_.joinable()) {
    sync_thread_.join();
  }
  std::lock_guard<std::mutex> guard(lock_);
  if (log_fp_) {
    CloseFile(log_fp_);
    log_fp_ = nullptr;
  }
}

VmlogStore::~VmlogStore() { Shutdown(); }

Vmlog::Vmlog(GuestKind kind, VmlogStore* store) : kind_(kind), store_(store) {
  FX_LOGS(INFO) << "Vmlog constructor guest=" << GuestKindName(kind_);
}

Vmlog::~Vmlog() { Shutdown(); }

const char* Vmlog::DtbNodePath() const {
  switch (kind_) {
    case GuestKind::Aibox:
      return "rooibok_vmlog_aibox";
    case GuestKind::Uos:
      return "rooibok_vmlog_uos";
  }
  return "rooibok_vmlog";
}

bool Vmlog::IsPowerOf2(uint64_t n) { return n != 0 && (n & (n - 1)) == 0; }

uint32_t Vmlog::U32Add(uint32_t a, uint32_t b) {
  uint32_t d;
  (void)__builtin_add_overflow(a, b, &d);
  return d;
}

uint32_t Vmlog::U32Sub(uint32_t a, uint32_t b) {
  uint32_t d;
  (void)__builtin_sub_overflow(a, b, &d);
  return d;
}

void Vmlog::Enable() {
  get_ = 0;
  __sync_synchronize();
  enabled_.store(true);
}

void Vmlog::Disable() { enabled_.store(false); }

int Vmlog::ReadLine(VmlogRb* log, uint32_t put, uint32_t get) {
  char c = '\0';
  const uint32_t aval_len = U32Sub(put, get);
  const uint32_t line_buffer_len = sizeof(line_buffer_) - 1;
  const size_t max_to_read = std::min(static_cast<size_t>(aval_len), static_cast<size_t>(line_buffer_len));
  const size_t mask = log->sz - 1;

  int i = 0;
  for (; i < static_cast<int>(max_to_read) && c != '\n';) {
    c = log->data[get & mask];
    line_buffer_[i++] = c;
    get = U32Add(get, 1);
  }
  line_buffer_[i] = '\0';
  return i;
}

zx_status_t Vmlog::DumpLogs() {
  if (log_ == nullptr) {
    return ZX_ERR_BAD_STATE;
  }

  zx_cache_flush(log_, kBufferSize, ZX_CACHE_FLUSH_DATA | ZX_CACHE_FLUSH_INVALIDATE);

  if (!IsPowerOf2(log_->sz)) {
    uint32_t mark = 0;
    memcpy(&mark, log_, sizeof(mark));
    if (mark != 0 && mark != last_mark_ &&
        (mark == kVmlogEarlyMark || mark == kVmlogMapMark || mark == kVmlogMmuMark)) {
      last_mark_ = mark;
      const char* name = "unknown";
      if (mark == kVmlogEarlyMark) {
        name = "reset";
      } else if (mark == kVmlogMapMark) {
        name = "maps";
      } else if (mark == kVmlogMmuMark) {
        name = "mmu";
      }
      FX_LOGS(INFO) << "vmlog mark guest=" << GuestKindName(kind_) << " " << name << " 0x"
                    << std::hex << mark << " (ring not inited)";
    }
    return ZX_ERR_SHOULD_WAIT;
  }

  uint32_t read_idx = get_;
  uint32_t write_idx;
  while ((write_idx = log_->put) != read_idx) {
    dump_state_.store(DumpState::kDumping);
    __sync_synchronize();

    const int read_chars = ReadLine(log_, write_idx, read_idx);
    __sync_synchronize();
    const uint32_t alloc = log_->alloc;

    if (U32Sub(alloc, read_idx) > log_->sz) {
      FX_LOGS_FIRST_N(WARNING, 10) << "log overflow, guest=" << GuestKindName(kind_);
      read_idx = U32Sub(alloc, log_->sz);
      continue;
    }

    int n = read_chars;
    while (n > 0 && (line_buffer_[n - 1] == '\n' || line_buffer_[n - 1] == '\r')) {
      --n;
    }
    if (n > 0) {
      line_buffer_[n] = '\0';
      if (store_) {
        store_->WriteLog(line_buffer_, static_cast<size_t>(n));
      } else {
        FX_LOGS(INFO) << "[VM " << Vmid(kind_) << "] " << line_buffer_;
      }
    }

    read_idx = U32Add(read_idx, static_cast<uint32_t>(read_chars));
  }
  get_ = read_idx;
  dump_state_.store(DumpState::kIdle);
  return ZX_OK;
}

void Vmlog::Notify() {
  if (!enabled_.load() || shutdown_.load()) {
    return;
  }
  std::lock_guard<std::mutex> guard(lock_);
  DumpLogs();
}

void Vmlog::Loop() {
  while (true) {
    if (shutdown_.load()) {
      FX_LOGS(INFO) << "Vmlog loop shutdown guest=" << GuestKindName(kind_);
      return;
    }
    zx_nanosleep(zx_deadline_after(ZX_MSEC(10)));
    if (!enabled_.load()) {
      continue;
    }
    if (dump_state_.load() == DumpState::kDumping) {
      continue;
    }
    std::lock_guard<std::mutex> guard(lock_);
    DumpLogs();
  }
}

zx_status_t Vmlog::Initialize(Guest* guest) {
  auto ram = GuestDram(kind_);
  if (!ram.has_value()) {
    FX_LOGS(ERROR) << "host DTB /rooibok has no " << GuestKindName(kind_) << " dram";
    return ZX_ERR_NOT_FOUND;
  }
  gpa_ = VmlogGpa(*ram, kind_);
  const uint64_t aperture = GuestLkAperture(kind_);
  if (gpa_ < ram->mem_base || gpa_ + kBufferSize > ram->mem_base + aperture) {
    FX_LOGS(ERROR) << "Vmlog gpa 0x" << std::hex << gpa_ << " size 0x" << kBufferSize
                   << " is past guest DRAM 0x" << ram->mem_base << "+0x" << aperture;
    return ZX_ERR_NO_RESOURCES;
  }

  // Drop the DRAM host alias of this 1 MiB. Map a dedicated physical VMO
  // CACHED (guest DRAM is also CACHED).
  zx_status_t status = guest->phys_mem().Unmap(gpa_, kBufferSize);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "vmlog unmap host alias 0x" << std::hex << gpa_;
    return status;
  }

  zx::resource mmio_resource;
  status = get_mmio_resource(&mmio_resource);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "vmlog mmio resource";
    return status;
  }
  status = zx::vmo::create_physical(mmio_resource, gpa_, kBufferSize, &vmo_);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "vmlog create_physical 0x" << std::hex << gpa_;
    return status;
  }
  status = vmo_.set_cache_policy(ZX_CACHE_POLICY_CACHED);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "vmlog CACHED";
    return status;
  }
  status = zx::vmar::root_self()->map(ZX_VM_PERM_READ | ZX_VM_PERM_WRITE, 0, vmo_, 0, kBufferSize,
                                      &mapped_);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "vmlog map";
    return status;
  }

  log_ = reinterpret_cast<VmlogRb*>(mapped_);
  memset(log_, 0, kBufferSize);
  zx_cache_flush(log_, kBufferSize, ZX_CACHE_FLUSH_DATA);
  memset(line_buffer_, 0, sizeof(line_buffer_));
  FX_LOGS(INFO) << "Vmlog reserved memory gpa: 0x" << std::hex << gpa_ << " size: 0x" << kBufferSize
                << " vaddr: " << log_;
  FX_LOGS(INFO) << "Vmlog success guest=" << GuestKindName(kind_);
  return ZX_OK;
}

zx_status_t Vmlog::Start() {
  if (thread_.joinable()) {
    return ZX_OK;
  }
  Enable();
  thread_ = std::thread(&Vmlog::Loop, this);
  FX_LOGS(INFO) << "Vmlog thread started guest=" << GuestKindName(kind_);
  return ZX_OK;
}

zx_status_t Vmlog::AddNode(void* dtb) const {
  if (fdt_check_header(dtb) != 0) {
    FX_LOGS(ERROR) << "Invalid device tree";
    return ZX_ERR_IO_DATA_INTEGRITY;
  }

  const char* dtb_node_path = DtbNodePath();
  int vmlog_offset = fdt_path_offset(dtb, (std::string("/") + dtb_node_path).c_str());
  if (vmlog_offset >= 0) {
    FX_LOGS(INFO) << "/" << dtb_node_path << " already in dtb";
    return ZX_OK;
  }
  vmlog_offset = fdt_add_subnode(dtb, 0, dtb_node_path);
  check_status(vmlog_offset, "vmlog");

  int ret = fdt_setprop_string(dtb, vmlog_offset, "compatible", "rooibok,vmlog");
  check_status(ret, "compatible");

  ret = fdt_setprop_u32(dtb, vmlog_offset, "notify-vmid", static_cast<uint32_t>(Vmid(kind_)));
  check_status(ret, "notify-vmid");

  ret = fdt_setprop_cells_u64(dtb, vmlog_offset, "reg", 4, static_cast<uint64_t>(gpa_), kBufferSize,
                              0, 0);
  check_status(ret, "reg");

  ret = fdt_setprop_cell(dtb, vmlog_offset, "offset", 0x0);
  check_status(ret, "offset");

  ret = fdt_setprop_string(dtb, vmlog_offset, "status", "okay");
  check_status(ret, "status");

  FX_LOGS(INFO) << "add /" << dtb_node_path << " dtb success";
  return ZX_OK;
}

zx_status_t Vmlog::ConfigureDtb(void* dtb) const { return AddNode(dtb); }

void Vmlog::Shutdown() {
  if (shutdown_.exchange(true)) {
    return;
  }

  FX_LOGS(INFO) << "Vmlog shutdown started guest=" << GuestKindName(kind_);
  Disable();

  if (thread_.joinable()) {
    thread_.join();
  }

  log_ = nullptr;
  if (mapped_ != 0) {
    zx::vmar::root_self()->unmap(mapped_, kBufferSize);
    mapped_ = 0;
  }
  vmo_.reset();
  memset(line_buffer_, 0, sizeof(line_buffer_));
  FX_LOGS(INFO) << "Vmlog shutdown successfully guest=" << GuestKindName(kind_);
}
