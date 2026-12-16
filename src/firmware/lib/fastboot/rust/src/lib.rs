// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

//! USB installer FFI without the deleted recovery installer tree.

use std::os::raw::c_char;
use zx::Status;

/// USB disk install is unavailable without recovery. Qemu virt does not use it.
#[no_mangle]
pub extern "C" fn install_from_usb(_source: *const c_char, _destination: *const c_char) -> i32 {
    Status::NOT_SUPPORTED.into_raw()
}
