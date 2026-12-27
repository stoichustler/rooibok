// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <lib/async-loop/cpp/loop.h>
#include <lib/async-loop/default.h>
#ifdef __ROOIBOK__
#include <lib/syslog/cpp/log_settings.h>
#endif

#include "src/rooibok/bin/guest_manager/guest_manager.h"
#ifdef __ROOIBOK__
#include "src/rooibok/bin/rbk/device/ivc_hub.h"
#endif

int main(int argc, char** argv) {
#ifdef __ROOIBOK__
  fuchsia_logging::LogSettingsBuilder builder;
  builder.WithTags({"vmm"}).BuildAndInitialize();
#endif
  async::Loop loop(&kAsyncLoopConfigAttachToCurrentThread);
  auto context = sys::ComponentContext::CreateAndServeOutgoingDirectory();
#ifdef __ROOIBOK__
  constexpr const char kGuestManagerUos[] = "fuchsia.virtualization.GuestManager.uos";
  constexpr const char kGuestManagerAibox[] = "fuchsia.virtualization.GuestManager.aibox";
  IvcHub ivc(context.get());
  GuestManager uos(loop.dispatcher(), context.get(), "/guest_pkg_uos/", "data/guest.cfg",
                   kGuestManagerUos, "fuchsia.virtualization.GuestLifecycle.uos");
  GuestManager aibox(loop.dispatcher(), context.get(), "/guest_pkg_aibox/", "data/guest.cfg",
                     kGuestManagerAibox, "fuchsia.virtualization.GuestLifecycle.aibox");
#else
  GuestManager manager(loop.dispatcher(), context.get());
#endif
  return loop.Run();
}
