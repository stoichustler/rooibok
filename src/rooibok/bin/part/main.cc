// Copyright 2026 The Fuchsia Authors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <dirent.h>
#include <errno.h>
#include <fidl/fuchsia.hardware.block.partition/cpp/wire.h>
#include <inttypes.h>
#include <lib/component/incoming/cpp/protocol.h>
#include <stdio.h>
#include <string.h>

#include <string>

#include <gpt/guid.h>

namespace {

constexpr char kClassBlock[] = "/dev/class/block";

void FormatSize(char* str, size_t maxlen, uint64_t size) {
  constexpr uint64_t k = 1024;
  const char* unit = "";
  uint64_t div = 1;
  if (size >= k * k * k * k) {
    unit = "T";
    div = k * k * k * k;
  } else if (size >= k * k * k) {
    unit = "G";
    div = k * k * k;
  } else if (size >= k * k) {
    unit = "M";
    div = k * k;
  } else if (size >= k) {
    unit = "K";
    div = k;
  }
  snprintf(str, maxlen, "%" PRIu64 "%s", size / div, unit);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) {
    fprintf(stderr, "Usage: %s\n", argv[0]);
    return 1;
  }

  DIR* dir = opendir(kClassBlock);
  if (!dir) {
    fprintf(stderr, "Error opening %s: %s\n", kClassBlock, strerror(errno));
    return 1;
  }

  printf("%-3s %-6s %-16s %s\n", "ID", "SIZE", "TYPE", "LABEL");
  while (dirent* de = readdir(dir)) {
    if (de->d_name[0] == '.') {
      continue;
    }

    std::string path = std::string(kClassBlock) + "/" + de->d_name;
    zx::result client =
        component::Connect<fuchsia_hardware_block_partition::Partition>(path.c_str());
    if (client.is_error()) {
      continue;
    }

    char sizestr[8] = {};
    if (const fidl::WireResult result = fidl::WireCall(client.value())->GetInfo(); result.ok()) {
      if (const fit::result response = result.value(); response.is_ok()) {
        const auto& info = response.value()->info;
        FormatSize(sizestr, sizeof(sizestr),
                   static_cast<uint64_t>(info.block_size) * info.block_count);
      }
    }

    std::string type;
    if (const fidl::WireResult result = fidl::WireCall(client.value())->GetTypeGuid();
        result.ok()) {
      const fidl::WireResponse response = result.value();
      if (response.status == ZX_OK && response.guid) {
        type = gpt::KnownGuid::TypeDescription(response.guid->value.data());
      }
    }

    std::string label;
    if (const fidl::WireResult result = fidl::WireCall(client.value())->GetName(); result.ok()) {
      const fidl::WireResponse response = result.value();
      if (response.status == ZX_OK && !response.name.is_null()) {
        label.assign(response.name.data(), response.name.size());
      }
    }

    printf("%-3s %-6s %-16s %s\n", de->d_name, sizestr, type.c_str(), label.c_str());
  }
  closedir(dir);
  return 0;
}
