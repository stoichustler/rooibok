// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use fidl_fuchsia_memory_attribution as fattribution;
use thiserror::Error;

#[derive(Error, Debug)]
pub enum AttributionServerObservationError {
    #[error("multiple pending observations for the same Observer")]
    GetUpdateAlreadyPending,
}

type GetAttributionFn = dyn Fn() -> Vec<fattribution::AttributionUpdate> + Send;

#[derive(Clone)]
pub struct AttributionServerHandle;

impl AttributionServerHandle {
    pub fn new_observer(
        &self,
        _control_handle: fattribution::ProviderControlHandle,
    ) -> Observer {
        Observer
    }

    pub fn new_publisher(&self) -> Publisher {
        Publisher
    }
}

pub struct Observer;

impl Observer {
    pub fn next(&self, _responder: fattribution::ProviderGetResponder) {}
}

pub struct Publisher;

impl Publisher {
    pub fn on_update(&self, _updates: Vec<fattribution::AttributionUpdate>) {}
}

pub struct AttributionServer;

impl AttributionServer {
    pub fn new(_state: Box<GetAttributionFn>) -> AttributionServerHandle {
        AttributionServerHandle
    }
}

pub type ObserverHandle = Observer;
