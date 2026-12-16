// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { kMaxDepth = 64 };

static void print_help(FILE* f) {
  fprintf(f,
          "Usage: tree [-a] [-d] [-L n] [path]\n"
          "  -a     include hidden names\n"
          "  -d     directories only\n"
          "  -L n   max depth\n");
}

typedef struct {
  char** names;
  size_t count;
  size_t cap;
} NameList;

static int name_cmp(const void* a, const void* b) {
  return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static bool add_name(NameList* list, const char* name) {
  if (list->count == list->cap) {
    size_t cap = list->cap ? list->cap * 2 : 16;
    char** names = realloc(list->names, cap * sizeof(char*));
    if (!names) {
      return false;
    }
    list->names = names;
    list->cap = cap;
  }
  char* copy = strdup(name);
  if (!copy) {
    return false;
  }
  list->names[list->count++] = copy;
  return true;
}

static void free_names(NameList* list) {
  for (size_t i = 0; i < list->count; ++i) {
    free(list->names[i]);
  }
  free(list->names);
  list->names = NULL;
  list->count = 0;
  list->cap = 0;
}

static void walk(const char* path, const char* prefix, int depth, int max_depth, bool show_hidden,
                 bool dirs_only) {
  if (depth >= max_depth) {
    return;
  }

  DIR* dir = opendir(path);
  if (!dir) {
    fprintf(stderr, "tree: %s: %s\n", path, strerror(errno));
    return;
  }

  NameList list = {0};
  struct dirent* ent;
  while ((ent = readdir(dir)) != NULL) {
    if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) {
      continue;
    }
    if (!strcmp(ent->d_name, "svc") || !strcmp(ent->d_name, "blob")) {
      continue;
    }
    if (!show_hidden && ent->d_name[0] == '.') {
      continue;
    }
    if (!add_name(&list, ent->d_name)) {
      fprintf(stderr, "tree: out of memory\n");
      closedir(dir);
      free_names(&list);
      return;
    }
  }
  closedir(dir);

  qsort(list.names, list.count, sizeof(char*), name_cmp);

  for (size_t i = 0; i < list.count; ++i) {
    char child[4096];
    if ((size_t)snprintf(child, sizeof(child), "%s/%s", path, list.names[i]) >= sizeof(child)) {
      fprintf(stderr, "tree: path too long: %s/%s\n", path, list.names[i]);
      continue;
    }

    struct stat st;
    if (lstat(child, &st) != 0) {
      fprintf(stderr, "tree: %s: %s\n", child, strerror(errno));
      continue;
    }
    const bool is_dir = S_ISDIR(st.st_mode);

    bool last = true;
    for (size_t j = i + 1; j < list.count; ++j) {
      char later[4096];
      if ((size_t)snprintf(later, sizeof(later), "%s/%s", path, list.names[j]) >= sizeof(later)) {
        continue;
      }
      struct stat later_st;
      if (lstat(later, &later_st) != 0) {
        continue;
      }
      if (dirs_only && !S_ISDIR(later_st.st_mode)) {
        continue;
      }
      last = false;
      break;
    }
    if (dirs_only && !is_dir) {
      continue;
    }
    printf("%s%s%s\n", prefix, last ? "└── " : "├── ", list.names[i]);
    if (is_dir) {
      char next_prefix[4096];
      if ((size_t)snprintf(next_prefix, sizeof(next_prefix), "%s%s", prefix,
                           last ? "    " : "│   ") >= sizeof(next_prefix)) {
        continue;
      }
      walk(child, next_prefix, depth + 1, max_depth, show_hidden, dirs_only);
    }
  }

  free_names(&list);
}

int main(int argc, char** argv) {
  bool show_hidden = false;
  bool dirs_only = false;
  int max_depth = kMaxDepth;
  const char* path = ".";

  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
      print_help(stdout);
      return 0;
    }
    if (!strcmp(argv[i], "-a")) {
      show_hidden = true;
      continue;
    }
    if (!strcmp(argv[i], "-d")) {
      dirs_only = true;
      continue;
    }
    if (!strcmp(argv[i], "-L")) {
      if (i + 1 >= argc) {
        print_help(stderr);
        return 1;
      }
      max_depth = atoi(argv[++i]);
      if (max_depth < 1) {
        fprintf(stderr, "tree: -L must be >= 1\n");
        return 1;
      }
      if (max_depth > kMaxDepth) {
        max_depth = kMaxDepth;
      }
      continue;
    }
    if (argv[i][0] == '-') {
      print_help(stderr);
      return 1;
    }
    path = argv[i];
  }

  struct stat st;
  if (lstat(path, &st) != 0) {
    fprintf(stderr, "tree: %s: %s\n", path, strerror(errno));
    return 1;
  }
  printf("%s\n", path);
  if (S_ISDIR(st.st_mode)) {
    walk(path, "", 0, max_depth, show_hidden, dirs_only);
  }
  return 0;
}
