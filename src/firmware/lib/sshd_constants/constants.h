// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_FIRMWARE_LIB_SSHD_CONSTANTS_CONSTANTS_H_
#define SRC_FIRMWARE_LIB_SSHD_CONSTANTS_CONSTANTS_H_

namespace sshd_host {
constexpr char kAuthorizedKeysBootloaderFileName[] = "authorized_keys";
constexpr char kAuthorizedKeyPathInData[] = "ssh/authorized_keys";
}  // namespace sshd_host

#endif  // SRC_FIRMWARE_LIB_SSHD_CONSTANTS_CONSTANTS_H_
