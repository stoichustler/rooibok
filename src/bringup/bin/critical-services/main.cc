// Copyright 2017 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <fidl/fuchsia.hardware.power.statecontrol/cpp/markers.h>
#include <fidl/fuchsia.hardware.power.statecontrol/cpp/wire.h>
#include <fidl/fuchsia.kernel/cpp/wire.h>
#include <lib/async-loop/cpp/loop.h>
#include <lib/async-loop/default.h>
#include <lib/component/incoming/cpp/protocol.h>
#include <lib/component/outgoing/cpp/outgoing_directory.h>
#include <lib/svc/outgoing.h>
#include <stdio.h>
#include <zircon/status.h>
#include <zircon/syscalls.h>

#include <thread>

#include <src/sys/lib/stdout-to-debuglog/cpp/stdout-to-debuglog.h>

#include "src/bringup/bin/critical-services/crashsvc/crashsvc.h"
#include "src/bringup/bin/critical-services/monitor.h"
#include "src/bringup/bin/critical-services/oom_watcher.h"
#include "src/bringup/bin/critical-services/pwrbtn_monitor_config.h"

namespace {
namespace statecontrol_fidl = fuchsia_hardware_power_statecontrol;

// Get the root job from the root job service.
zx::result<zx::job> GetRootJob() {
  auto connect_result = component::Connect<fuchsia_kernel::RootJob>();

  if (connect_result.is_error()) {
    return zx::error(connect_result.status_value());
  }

  auto response = fidl::WireCall(connect_result.value())->Get();
  if (response.status() != ZX_OK) {
    printf("critical-services: Service didn't give us the root job: %u\n", response.status());
    return zx::error(response.status());
  }

  zx::job root_job = std::move(response.value().job);
  return zx::ok(std::move(root_job));
}

// Gets a handle to the system's OOM event and places it in the `zx::event`
// object pointed to by the `event_handle_out` parameter.
zx_status_t GetOomEvent(zx::job& root_job, zx::event* event_handle_out) {
  return zx_system_get_event(root_job.get(), ZX_SYSTEM_EVENT_OUT_OF_MEMORY,
                             event_handle_out->reset_and_get_address());
}

bool StartOomWatcher(pwrbtn::OomWatcher* watcher, async_dispatcher_t* dispatcher) {
  auto pwr_client_req = component::Connect<statecontrol_fidl::Admin>();
  if (!pwr_client_req.is_ok()) {
    return false;
  }

  zx::event event_handle;
  zx::result get_root_job = GetRootJob();
  if (!get_root_job.is_ok()) {
    printf("critical-services: failed to get root job, OOM events will not be monitored: %s\n",
           get_root_job.status_string());
    return false;
  }
  zx::job& root_job = get_root_job.value();

  zx_status_t status = GetOomEvent(root_job, &event_handle);
  if (status != ZX_OK) {
    printf("critical-services: couldn't get the OOM system event: %u\n", status);
    return false;
  }
  status =
      watcher->WatchForOom(dispatcher, std::move(event_handle), std::move(pwr_client_req.value()));
  if (status != ZX_OK) {
    printf("critical-services: OOM watcher object failed to initialize: %u\n", status);
    return false;
  }
  printf("critical-services: OOM monitoring active\n");
  return true;
}

void RunOomThread() {
  std::unique_ptr<pwrbtn::OomWatcher> oom_watcher = std::make_unique<pwrbtn::OomWatcher>();

  async::Loop oom_loop(&kAsyncLoopConfigAttachToCurrentThread);
  if (StartOomWatcher(oom_watcher.get(), oom_loop.dispatcher())) {
    oom_loop.Run();
  }
}

void RunCrashSvcThread(bool exception_handler_available) {
  // Get the root job.
  zx::result<zx::job> root_job = GetRootJob();
  if (!root_job.is_ok()) {
    printf("critical-services: failed to get root job, crashsvc will not be started: %s\n",
           root_job.status_string());
    return;
  }

  zx::channel exception_channel;
  if (zx_status_t status = root_job->create_exception_channel(0, &exception_channel);
      status != ZX_OK) {
    fprintf(stderr, "critical-services: error: Failed to create exception channel: %s",
            zx_status_get_string(status));
    return;
  }

  fidl::ClientEnd<fuchsia_io::Directory> svc;
  if (exception_handler_available) {
    zx::result result = component::OpenServiceRoot();
    if (result.is_error()) {
      fprintf(stderr, "critical-services: unable to open service root: %s\n",
              result.status_string());
      return;
    }
    svc = std::move(result.value());
  }
  async::Loop loop(&kAsyncLoopConfigNeverAttachToThread);
  zx::result crashsvc =
      start_crashsvc(loop.dispatcher(), std::move(exception_channel), std::move(svc));
  if (crashsvc.is_error()) {
    // The system can still function without crashsvc, log the error but
    // keep going.
    fprintf(stderr, "critical-services: error: Failed to start crashsvc: %d (%s).\n",
            crashsvc.error_value(), crashsvc.status_string());
    return;
  }
  zx_status_t status = loop.Run();
  ZX_ASSERT_MSG(status == ZX_OK, "%s", zx_status_get_string(status));
}

}  // namespace

int main(int argc, char** argv) {
  if (StdoutToDebuglog::Init() != ZX_OK) {
    return 1;
  }

  // Declare the looper
  async::Loop loop(&kAsyncLoopConfigNeverAttachToThread);

  // Declare some structures needed for the duration of the program, some of
  // these are shared between different tasks.
  pwrbtn::PowerButtonMonitor monitor{loop.dispatcher()};

  // Start the thread and looper that will listen for OOM events.
  std::thread oom_thread(RunOomThread);

  auto config = pwrbtn_monitor_config::Config::TakeFromStartupHandle();

  // Handle exceptions on another thread; the system won't deliver exceptions to the thread that
  // generated them.
  std::thread crashsvc(RunCrashSvcThread, config.exception_handler_available());

  component::OutgoingDirectory outgoing{loop.dispatcher()};
  zx::result result = outgoing.ServeFromStartupInfo();
  if (!result.is_ok()) {
    printf("critical-services: failed to ServeFromStartupInfo: %s\n", result.status_string());
    return 1;
  }

  result = outgoing.AddUnmanagedProtocol<fuchsia_power_button::Monitor>(monitor.Publish());
  if (!result.is_ok()) {
    printf("critical-services: failed to AddEntry: %s\n", result.status_string());
    return 1;
  }

  loop.Run();

  // Wait for the oom thread and crashsvc thread to exit
  oom_thread.join();
  crashsvc.join();

  return 1;
}
