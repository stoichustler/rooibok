// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_SECURITY_LIB_KMS_STATELESS_KEYSAFE_H_
#define SRC_SECURITY_LIB_KMS_STATELESS_KEYSAFE_H_

#include <tee-client-api/tee_client_api.h>

#define TA_KEYSAFE_UUID                                                            \
  {                                                                                \
    0x808032e0, 0xfd9e, 0x4e6f, { 0x88, 0x96, 0x54, 0x47, 0x35, 0xc9, 0x84, 0x80 } \
  }

#define TA_KEYSAFE_CMD_GET_USER_DATA_STORAGE_KEY 0
#define TA_KEYSAFE_CMD_ROTATE_HARDWARE_DERIVED_KEY 1

#endif  // SRC_SECURITY_LIB_KMS_STATELESS_KEYSAFE_H_
