// Copyright 2025 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "wrapper.h"

#include "src/__support/CPP/string_view.h"
#include "src/__support/arg_list.h"
#include "src/__support/printf_core/printf_main.h"
#include "src/__support/printf_core/writer.h"

namespace LIBC_NAMESPACE::printf_core {

namespace {

struct WriteBufferHook {
  int (*write)(std::string_view str, void* hook);
  void* hook;
};

int wrapper_write_sink(cpp::string_view str, void* arg) {
  auto* hook = static_cast<WriteBufferHook*>(arg);
  return hook->write({str.data(), str.size()}, hook->hook);
}

}  // namespace

int PrintfImpl(int (*write)(std::string_view str, void* hook), void* hook, std::span<char> buffer,
               PrintfNewline newline, const char* format, va_list args) {
  WriteBufferHook write_buffer_hook = {.write = write, .hook = hook};
  Writer writer = make_writer(buffer.data(), buffer.size(),
                              &overflow_write_flush_to_sink<char, wrapper_write_sink>,
                              &write_buffer_hook);

  internal::ArgList arg_list{args};
  auto result = printf_main(&writer, format, arg_list);
  if (newline == PrintfNewline::kYes) {
    (void)writer.write(cpp::string_view("\n"));
  }
  int flushval = writer.get_write_buffer().flush_to_sink<wrapper_write_sink>(&write_buffer_hook);
  if (!result.has_value()) {
    return -result.error();
  }
  if (flushval != WRITE_OK) {
    return flushval;
  }
  return static_cast<int>(result.value());
}

}  // namespace LIBC_NAMESPACE::printf_core
