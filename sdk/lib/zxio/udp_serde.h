// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SDK_LIB_ZXIO_UDP_SERDE_H_
#define SDK_LIB_ZXIO_UDP_SERDE_H_

#include <fidl/fuchsia.posix.socket/cpp/wire.h>
#include <lib/fit/result.h>
#include <lib/stdcompat/span.h>

enum SerializeSendMsgMetaError {
  SerializeSendMsgMetaErrorNone = 0,
  SerializeSendMsgMetaErrorFailed = 1,
};

SerializeSendMsgMetaError serialize_send_msg_meta(
    fuchsia_posix_socket::wire::SendMsgMeta& meta, cpp20::span<uint8_t> buf);

fit::result<fit::failed, fuchsia_posix_socket::wire::RecvMsgMeta> deserialize_recv_msg_meta(
    cpp20::span<uint8_t> buf);

#endif  // SDK_LIB_ZXIO_UDP_SERDE_H_
