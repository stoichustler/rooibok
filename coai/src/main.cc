#include "debug.h"
#include "editor.h"
#include "term.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

int main(int argc, char** argv) {
  bool debug = std::getenv("COAI_DEBUG") && std::getenv("COAI_DEBUG")[0];
  const char* path = "";
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "-d") == 0 || std::strcmp(argv[i], "--debug") == 0) {
      debug = true;
      continue;
    }
    if (argv[i][0] != '-') {
      path = argv[i];
      continue;
    }
    std::fprintf(stderr, "coai: unknown flag %s\n", argv[i]);
    return 2;
  }
  debug_init(debug);
  debug_install_crash();  // always restore tty on Abort / SEGV
  debug_log("start path=%s", path[0] ? path : "(none)");

  auto term = std::make_unique<Term>();
  if (!term->ok()) {
    std::fprintf(stderr, "coai: need a tty\n");
    return 1;
  }
  auto ed = std::make_unique<Editor>(*term, true);
  ed->open(path);
  int rc = ed->run();
  debug_log("exit %d", rc);
  return rc;
}
