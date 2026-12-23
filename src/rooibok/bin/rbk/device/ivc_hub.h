// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_BIN_RBK_DEVICE_IVC_HUB_H_
#define SRC_ROOIBOK_BIN_RBK_DEVICE_IVC_HUB_H_

#include <fuchsia/rooibok/ivc/cpp/fidl.h>
#include <fuchsia/virtualization/cpp/fidl.h>
#include <lib/fidl/cpp/binding.h>
#include <lib/fidl/cpp/binding_set.h>
#include <lib/sys/cpp/component_context.h>

#include <map>
#include <memory>

#include "src/rooibok/bin/rbk/vmid.h"

// Host splice for UOS (CID 3) and AIBOX (CID 4). Each VMM attaches its
// HostVsockEndpoint; guest-to-guest Connect is forwarded to the peer VMM.
class IvcHub : public fuchsia::rooibok::ivc::Hub {
 public:
  explicit IvcHub(sys::ComponentContext* context);

  // |fuchsia.rooibok.ivc.Hub|
  void Attach(uint32_t cid, fidl::InterfaceHandle<fuchsia::virtualization::HostVsockEndpoint> vsock,
              fidl::InterfaceRequest<fuchsia::rooibok::ivc::Forward> forward,
              AttachCallback callback) override;

 private:
  class Forwarder : public fuchsia::rooibok::ivc::Forward {
   public:
    Forwarder(IvcHub* hub, uint32_t src_cid);
    void Connect(uint32_t dst_cid, uint32_t dst_port, ConnectCallback callback) override;

   private:
    IvcHub* hub_;
    uint32_t src_cid_;
  };

  struct Guest {
    fuchsia::virtualization::HostVsockEndpointPtr vsock;
    std::unique_ptr<Forwarder> forwarder;
    fidl::Binding<fuchsia::rooibok::ivc::Forward> binding;
    explicit Guest(std::unique_ptr<Forwarder> f)
        : forwarder(std::move(f)), binding(forwarder.get()) {}
  };

  fidl::BindingSet<fuchsia::rooibok::ivc::Hub> bindings_;
  std::map<uint32_t, std::unique_ptr<Guest>> guests_;
};

#endif  // SRC_ROOIBOK_BIN_RBK_DEVICE_IVC_HUB_H_
