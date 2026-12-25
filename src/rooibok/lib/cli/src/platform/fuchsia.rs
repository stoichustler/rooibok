// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::platform::PlatformServices;
use anyhow::{Context, Result};
use async_trait::async_trait;
use fidl::endpoints::{create_proxy, DiscoverableProtocolMarker, ProtocolMarker};
use fidl_fuchsia_virtualization::{
    GuestManagerMarker, GuestManagerProxy, LinuxManagerMarker, LinuxManagerProxy,
};
use guest_cli_args::GuestType;

pub struct FuchsiaPlatformServices;

impl FuchsiaPlatformServices {
    pub fn new() -> Self {
        Self
    }
}

fn connect_proxy<T: ProtocolMarker + DiscoverableProtocolMarker>(path: &str) -> Result<T::Proxy> {
    let (proxy, server) = create_proxy::<T>();
    fdio::service_connect(path, server.into_channel())
        .with_context(|| format!("connect {path}"))?;
    Ok(proxy)
}

#[async_trait(?Send)]
impl PlatformServices for FuchsiaPlatformServices {
    async fn connect_to_manager(&self, guest_type: GuestType) -> Result<GuestManagerProxy> {
        connect_proxy::<GuestManagerMarker>(&format!(
            "/svc/{}",
            guest_type.guest_manager_interface()
        ))
        .context("Failed to connect to manager service")
    }

    async fn connect_to_linux_manager(&self) -> Result<LinuxManagerProxy> {
        connect_proxy::<LinuxManagerMarker>(&format!("/svc/{}", LinuxManagerMarker::PROTOCOL_NAME))
            .context("Failed to connect to linux manager service")
    }
}
