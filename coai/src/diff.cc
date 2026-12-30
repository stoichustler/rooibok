#include "diff.h"

#include <fcntl.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace {

std::string run_git(const char* const argv[]) {
  int fds[2];
  if (pipe(fds) < 0) return {};
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return {};
  }
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], STDOUT_FILENO);
    int null = open("/dev/null", O_WRONLY);
    if (null >= 0) {
      dup2(null, STDERR_FILENO);
      if (null > 2) close(null);
    }
    close(fds[1]);
    execvp(argv[0], const_cast<char* const*>(argv));
    _exit(127);
  }
  close(fds[1]);
  std::string out;
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(fds[0], buf, sizeof(buf));
    if (n < 0) break;
    if (n == 0) break;
    out.append(buf, static_cast<size_t>(n));
  }
  close(fds[0]);
  int st = 0;
  waitpid(pid, &st, 0);
  return out;
}

std::vector<std::string> split_lines(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == '\n') {
      if (!cur.empty() && cur.back() == '\r') cur.pop_back();
      out.push_back(std::move(cur));
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) {
    if (cur.back() == '\r') cur.pop_back();
    out.push_back(std::move(cur));
  }
  return out;
}

std::string git_root() {
  const char* argv[] = {"git", "rev-parse", "--show-toplevel", nullptr};
  std::string r = run_git(argv);
  while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
  return r;
}

std::vector<std::string> read_worktree(const std::string& path) {
  auto read = [](const std::string& p) {
    std::vector<std::string> lines;
    std::ifstream in(p);
    if (!in) return lines;
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      lines.push_back(std::move(line));
    }
    return lines;
  };
  auto lines = read(path);
  if (!lines.empty()) return lines;
  std::string root = git_root();
  if (root.empty()) return lines;
  return read(root + "/" + path);
}

std::string git_rel(const std::string& path) {
  std::string p = path;
  if (p.empty()) return p;
  if (p[0] != '/') {
    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd))) p = std::string(cwd) + "/" + p;
  }
  std::string root = git_root();
  if (root.empty()) return path;
  if (p.size() >= root.size() && p.compare(0, root.size(), root) == 0) {
    std::string rel = p.substr(root.size());
    while (!rel.empty() && rel[0] == '/') rel.erase(rel.begin());
    return rel;
  }
  return path;
}

bool git_tracked(const std::string& rel) {
  if (rel.empty()) return false;
  const char* argv[] = {"git", "ls-files", "--error-unmatch", "--", rel.c_str(), nullptr};
  std::string out = run_git(argv);
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  return !out.empty();
}

std::vector<std::string> git_show(const std::string& path) {
  // Porcelain paths are repo-root relative. Absolute editor paths need stripping.
  std::string rel = path;
  if (!rel.empty() && rel[0] == '/') rel = git_rel(path);
  if (rel.empty()) rel = path;
  std::string spec = "HEAD:" + rel;
  const char* argv[] = {"git", "show", spec.c_str(), nullptr};
  return split_lines(run_git(argv));
}

void push_same(std::vector<DiffRow>* rows, const std::string& s, int* lno, int* rno) {
  DiffRow r;
  r.left_kind = r.right_kind = DiffRow::Same;
  r.left_no = (*lno)++;
  r.right_no = (*rno)++;
  r.left = s;
  r.right = s;
  rows->push_back(std::move(r));
}

void push_del(std::vector<DiffRow>* rows, const std::string& s, int* lno) {
  DiffRow r;
  r.left_kind = DiffRow::Del;
  r.right_kind = DiffRow::Gap;
  r.left_no = (*lno)++;
  r.left = s;
  rows->push_back(std::move(r));
}

void push_add(std::vector<DiffRow>* rows, const std::string& s, int* rno) {
  DiffRow r;
  r.left_kind = DiffRow::Gap;
  r.right_kind = DiffRow::Add;
  r.right_no = (*rno)++;
  r.right = s;
  rows->push_back(std::move(r));
}

std::vector<DiffRow> align(const std::vector<std::string>& a, const std::vector<std::string>& b) {
  const int n = static_cast<int>(a.size());
  const int m = static_cast<int>(b.size());
  int lno = 1, rno = 1;
  std::vector<DiffRow> rows;
  int p = 0;
  while (p < n && p < m && a[static_cast<size_t>(p)] == b[static_cast<size_t>(p)]) {
    push_same(&rows, a[static_cast<size_t>(p)], &lno, &rno);
    ++p;
  }
  int sa = n, sb = m;
  while (sa > p && sb > p && a[static_cast<size_t>(sa - 1)] == b[static_cast<size_t>(sb - 1)]) {
    --sa;
    --sb;
  }
  int n2 = sa - p;
  int m2 = sb - p;
  // shortcut: LCS table blows up on huge files; dump both sides unaligned.
  if (n2 > 2500 || m2 > 2500) {
    for (int i = p; i < sa; ++i) push_del(&rows, a[static_cast<size_t>(i)], &lno);
    for (int j = p; j < sb; ++j) push_add(&rows, b[static_cast<size_t>(j)], &rno);
  } else if (n2 > 0 || m2 > 0) {
    std::vector<std::vector<int>> dp(static_cast<size_t>(n2 + 1),
                                    std::vector<int>(static_cast<size_t>(m2 + 1), 0));
    for (int i = n2 - 1; i >= 0; --i) {
      for (int j = m2 - 1; j >= 0; --j) {
        if (a[static_cast<size_t>(p + i)] == b[static_cast<size_t>(p + j)])
          dp[static_cast<size_t>(i)][static_cast<size_t>(j)] =
              dp[static_cast<size_t>(i + 1)][static_cast<size_t>(j + 1)] + 1;
        else
          dp[static_cast<size_t>(i)][static_cast<size_t>(j)] =
              std::max(dp[static_cast<size_t>(i + 1)][static_cast<size_t>(j)],
                       dp[static_cast<size_t>(i)][static_cast<size_t>(j + 1)]);
      }
    }
    int i = 0, j = 0;
    while (i < n2 && j < m2) {
      if (a[static_cast<size_t>(p + i)] == b[static_cast<size_t>(p + j)]) {
        push_same(&rows, a[static_cast<size_t>(p + i)], &lno, &rno);
        ++i;
        ++j;
      } else if (dp[static_cast<size_t>(i + 1)][static_cast<size_t>(j)] >=
                 dp[static_cast<size_t>(i)][static_cast<size_t>(j + 1)]) {
        push_del(&rows, a[static_cast<size_t>(p + i)], &lno);
        ++i;
      } else {
        push_add(&rows, b[static_cast<size_t>(p + j)], &rno);
        ++j;
      }
    }
    while (i < n2) {
      push_del(&rows, a[static_cast<size_t>(p + i)], &lno);
      ++i;
    }
    while (j < m2) {
      push_add(&rows, b[static_cast<size_t>(p + j)], &rno);
      ++j;
    }
  }
  for (int i = sa; i < n; ++i) push_same(&rows, a[static_cast<size_t>(i)], &lno, &rno);
  return rows;
}

}  // namespace

bool DiffView::open() {
  files_.clear();
  commits_.clear();
  rows_.clear();
  sel_ = 0;
  path_.clear();
  err_.clear();
  collect();
  collect_log();
  if (files_.empty() && err_.empty()) err_ = "no changes";
  return !files_.empty();
}

void DiffView::close() {
  files_.clear();
  commits_.clear();
  rows_.clear();
  sel_ = 0;
  path_.clear();
}

void DiffView::collect() {
  // Paths relative to the repo root, same set as `git status` (not -uall).
  const char* argv[] = {"git", "-c", "status.relativePaths=false", "status", "--porcelain=v1",
                        nullptr};
  std::string out = run_git(argv);
  if (out.empty()) {
    // Distinguish "not a git repo" from "clean".
    const char* rev[] = {"git", "rev-parse", "--is-inside-work-tree", nullptr};
    std::string r = run_git(rev);
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
    if (r != "true") err_ = "not a git repo";
    return;
  }
  std::istringstream in(out);
  std::string line;
  while (std::getline(in, line)) {
    if (line.size() < 4) continue;
    char x = line[0], y = line[1];
    std::string p = line.substr(3);
    auto arrow = p.find(" -> ");
    if (arrow != std::string::npos) p = p.substr(arrow + 4);
    if (!p.empty() && p[0] == '"') {
      if (p.size() >= 2 && p.back() == '"') p = p.substr(1, p.size() - 2);
    }
    DiffFile f;
    f.path = p;
    if (x == '?' || y == '?') f.status = '?';
    else if (x == 'A' && y != 'D')
      f.status = 'A';
    else if (x == 'D' || y == 'D')
      f.status = 'D';
    else if (x == 'R' || y == 'R')
      f.status = 'R';
    else if (x == 'C' || y == 'C')
      f.status = 'C';
    else
      f.status = 'M';
    files_.push_back(std::move(f));
    if (files_.size() >= 400) break;
  }
}

void DiffView::collect_log() {
  commits_.clear();
  const char* argv[] = {"git", "log", "--oneline", "-n", "80", nullptr};
  commits_ = split_lines(run_git(argv));
}

void DiffView::select(size_t i) {
  if (i >= files_.size()) return;
  sel_ = i;
  load(i, {}, {});
}

void DiffView::load_path(const std::string& path, const std::vector<std::string>& buf_lines) {
  path_ = path;
  if (files_.empty()) return;
  size_t best = sel_;
  if (!path.empty()) {
    for (size_t i = 0; i < files_.size(); ++i) {
      const std::string& p = files_[i].path;
      if (path == p ||
          (path.size() > p.size() &&
           path.compare(path.size() - p.size(), p.size(), p) == 0)) {
        best = i;
        break;
      }
    }
  }
  sel_ = best;
  load(best, path, buf_lines);
}

void DiffView::load(size_t i, const std::string& cur_path, const std::vector<std::string>& buf_lines) {
  rows_.clear();
  if (i >= files_.size()) return;
  const DiffFile& f = files_[i];
  std::vector<std::string> old_l, new_l;
  if (f.status != 'A' && f.status != '?') old_l = git_show(f.path);
  bool use_buf = !cur_path.empty() && !buf_lines.empty() &&
                 (cur_path == f.path ||
                  (cur_path.size() > f.path.size() &&
                   cur_path.compare(cur_path.size() - f.path.size(), f.path.size(), f.path) == 0));
  if (f.status == 'D') {
    new_l.clear();
  } else if (use_buf) {
    new_l = buf_lines;
  } else {
    new_l = read_worktree(f.path);
  }
  rows_ = align(old_l, new_l);
}

int DiffView::first_change() const {
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (rows_[i].left_kind != DiffRow::Same) return static_cast<int>(i);
  }
  return 0;
}

std::vector<char> DiffView::line_marks(const std::string& path, const std::vector<std::string>& lines) {
  std::vector<char> marks(lines.size(), ' ');
  if (path.empty()) return marks;
  {
    const char* rev[] = {"git", "rev-parse", "--is-inside-work-tree", nullptr};
    std::string r = run_git(rev);
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
    if (r != "true") return marks;
  }
  std::string rel = git_rel(path);
  if (!git_tracked(rel)) {
    if (!lines.empty())
      for (char& m : marks) m = '+';
    return marks;
  }
  std::vector<std::string> old_l = git_show(rel);
  if (old_l.empty()) return marks;
  auto rows = align(old_l, lines);
  size_t ri = 0;
  for (const auto& row : rows) {
    if (row.right_kind == DiffRow::Gap) continue;
    if (ri >= marks.size()) break;
    if (row.right_kind == DiffRow::Add) {
      marks[ri] = '+';
    } else if (row.left_kind == DiffRow::Del) {
      // paired change: deletion then this add already handled; leftover del is '-'
    } else if (row.left_kind != DiffRow::Same) {
      marks[ri] = '~';
    }
    ++ri;
  }
  // Walk again: a Del followed by Add on the same visual pair is '~' on the new line.
  ri = 0;
  bool pending_del = false;
  for (const auto& row : rows) {
    if (row.left_kind == DiffRow::Del && row.right_kind == DiffRow::Gap) {
      pending_del = true;
      continue;
    }
    if (row.right_kind == DiffRow::Gap) continue;
    if (ri >= marks.size()) break;
    if (pending_del && row.right_kind == DiffRow::Add) marks[ri] = '~';
    pending_del = false;
    ++ri;
  }
  return marks;
}
