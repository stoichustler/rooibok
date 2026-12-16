// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use std::sync::atomic::{AtomicU64, Ordering};
use zx::HandleBased;

pub struct PageRefaultCounter {
    count: AtomicU64,
    vmo: zx::Vmo,
}

impl PageRefaultCounter {
    pub fn new() -> Result<Self, zx::Status> {
        Ok(Self { count: AtomicU64::new(0), vmo: zx::Vmo::create(8)? })
    }

    pub fn from_vmo_readonly(vmo: zx::Vmo) -> Result<Self, zx::Status> {
        Ok(Self { count: AtomicU64::new(0), vmo })
    }

    pub fn increment(&self, n: u64, order: Ordering) {
        self.count.fetch_add(n, order);
    }

    pub fn read(&self, order: Ordering) -> u64 {
        self.count.load(order)
    }

    pub fn readonly_vmo(&self) -> Result<zx::Vmo, zx::Status> {
        self.vmo.duplicate_handle(zx::Rights::SAME_RIGHTS)
    }
}
