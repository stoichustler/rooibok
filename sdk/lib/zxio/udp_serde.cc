// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "sdk/lib/zxio/udp_serde.h"

SerializeSendMsgMetaError serialize_send_msg_meta(
    fuchsia_posix_socket::wire::SendMsgMeta& meta, cpp20::span<uint8_t> buf) {
  (void)meta;
  (void)buf;
  return SerializeSendMsgMetaErrorNone;
}

fit::result<fit::failed, fuchsia_posix_socket::wire::RecvMsgMeta> deserialize_recv_msg_meta(
    cpp20::span<uint8_t> buf) {
  (void)buf;
  return fit::failed();
}
