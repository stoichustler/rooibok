#pragma once

#include "agent/agent.h"
#include "buffer.h"
#include "diff.h"
#include "find.h"
#include "shell.h"
#include "tags.h"
#include "term.h"
#include "tree.h"

#include <string>
#include <time.h>
#include <vector>

class Editor : public AgentHost {
 public:
  explicit Editor(Term& term, bool splash = true);

  bool open(const std::string& path);
  void new_scratch(bool stash = true);
  int run();  // 0 ok, 1 error

  std::string workspace() const override;
  std::string buf_path() const override;
  std::string buf_text() const override;
  std::string project_rules() const override;
  bool set_buf_text(const std::string& text, std::string* err) override;
  void file_written(const std::string& path) override;

 private:
  enum class Mode {
    Normal, Insert, Command, Tree, Find, Shell, TreeInput, Agent, Subst, Diff, Search, Help
  };

  void draw();
  void draw_splash();
  void draw_buffer();
  void draw_tabs();
  void draw_pomo();
  void draw_footer();
  void draw_command_popup();
  void draw_tree_popup();
  void draw_yank_toast();
  void draw_find_popup();
  void draw_shell_popup();
  void draw_agent();
  void draw_subst();
  void draw_diff();
  void draw_help();
  void draw_which_key();
  void arm_space();
  bool handle_normal(int k);
  bool handle_insert(int k);
  bool handle_command(int k);
  bool handle_tree(int k);
  bool handle_tree_input(int k);
  bool handle_find(int k);
  bool handle_find_mouse();
  bool handle_shell(int k);
  bool handle_shell_mouse();
  void copy_shell_sel();
  bool handle_agent(int k);
  bool handle_agent_mouse();
  void open_agent();
  void send_agent();
  void agent_scroll(int n);
  void agent_draft_left();
  void agent_draft_right();

  void open_tree();
  bool idle() const;
  void sync_splash();
  void open_shell();
  void close_shell();
  void pump_shell();
  bool open_tree_entry();
  bool yank_tree_path(bool absolute);
  bool handle_tree_mouse();
  bool handle_buffer_mouse();
  bool mouse_to_pos(int my, int mx, size_t* row, size_t* col);
  bool sel_covers(size_t row, size_t col) const;
  void clear_sel();
  void sel_bounds(size_t* ar, size_t* ac, size_t* br, size_t* bc) const;
  std::string sel_text() const;
  void delete_sel();
  void paste_text(const std::string& s, bool linewise);
  bool yank_sel(bool to_clip, bool cut);
  bool op_line(char op);
  void snapshot();
  bool undo_last();
  bool redo_last();
  bool repeat_last();
  void remember_change(char kind);
  bool complete();
  void apply_complete(size_t i);
  void apply_complete_pick(const std::string& pick, size_t a, size_t n);
  void open_outline();
  bool close_buf(bool force);
  void toggle_split();
  int repeat() const;
  void word_end(size_t* r, size_t* c, bool inner) const;
  void word_begin(size_t* r, size_t* c) const;
  bool op_word(char op, bool inner);
  void refresh_git();
  char git_mark(size_t row) const;
  void begin_tree_input(bool rename);
  bool commit_tree_input();
  bool confirm_tree_delete();
  bool do_tree_delete();
  bool shift_indent(bool left);
  bool open_tree_file(const std::string& path, bool split, bool hex = false);
  void open_find(Finder::Mode mode);
  void open_find_buffer();
  bool open_find_hit();
  void clamp_cursor();
  void set_curswant();
  void move_left();
  void move_right();
  void move_up();
  void move_down();
  void place_cursor();
  struct WrapSeg {
    size_t row = 0;
    size_t b0 = 0;
    size_t b1 = 0;
    int indent = 0;
    bool first = true;
  };
  int cell_w(char32_t cp, int col) const;
  int wrap_hang(const std::string& ln) const;
  std::vector<WrapSeg> wrap_line(size_t row, int width) const;
  void vis_at(size_t row, size_t col, int* vis, int* xoff) const;
  void pos_from_vis(int vis, int xoff, size_t* row, size_t* col) const;
  int vis_count() const;
  int vis_top_of(size_t row) const;
  void wrap_refresh() const;
  int gutter_width() const;
  int pane_x0() const;
  int pane_cols() const;
  int text_x0() const;
  int text_width() const;
  void swap_with_other();
  int disp_col(const std::string& s, size_t byte_i) const;
  size_t byte_col(const std::string& s, int width) const;
  int tabstop() const;
  int shiftwidth() const;
  int line_indent(const std::string& s) const;
  int active_indent() const;
  void set_indent(int w);
  void insert_indent_unit();
  void apply_auto_indent(const std::string& lead);
  bool outdent_backspace();
  std::string indent_unit() const;
  std::string code_lead(const std::string& s) const;
  bool code_line_opens(const std::string& s) const;
  bool code_line_closes(const std::string& s) const;
  std::string next_code_indent(const std::string& prev) const;
  bool insert_newline();
  bool insert_pair(char32_t k);
  bool skip_close(char32_t k);
  bool toggle_comment();
  bool toggle_case();
  void sync_from_disk();
  void refresh_tree();
  enum class AfterSave { Stay, Close, ResumeQuit, Exit, New };
  bool do_command(const std::string& cmd);
  void ask_save_name(AfterSave after);
  void begin_save_ask(AfterSave after);
  bool apply_after_save(bool discard);
  bool commit_save_name();
  bool quit_if_ok();
  bool has_other_bufs() const;
  bool begin_subst(const std::string& cmd);
  bool handle_subst(int k);
  bool apply_subst();
  bool handle_diff(int k);
  bool handle_help(int k);
  void open_help();
  bool handle_diff_mouse();
  bool open_diff_file();
  void open_diff();
  std::string ident_at_cursor() const;
  int line_of_pattern(const std::string& path, const std::string& pat) const;
  bool jump_tag();
  bool jump_back();
  void apply_tag(const TagHit& h);
  void open_tag_hits(const std::string& name, const std::vector<TagHit>& hits);
  void center_on_row();
  void set_jump_hl(size_t row, size_t col, size_t len);
  bool search_from(size_t row, size_t col, bool fwd, bool wrap);
  bool search_next(bool fwd);
  bool search_word(bool fwd);
  bool word_bound_ok(const std::string& ln, size_t at) const;
  void collect_search_hits(size_t row, const std::string& ln, std::vector<size_t>* hits) const;
  void show_search_count();
  void stash_buf();
  bool scratch_empty() const;
  bool switch_buf(size_t i);
  void open_bufs();
  bool show_tabs() const;
  int text_top() const;
  int text_inner_h() const;
  bool click_tab(int mx);
  void pomo_label(char* out, size_t n, Rgb* fg, int* fill) const;
  int pomo_width() const;

  Term& term_;
  Buffer buf_;
  Mode mode_ = Mode::Normal;
  size_t row_ = 0;
  size_t col_ = 0;  // byte offset
  int curswant_ = 0;  // preferred display column, like Vim w_curswant
  int top_ = 0;   // visual-line scroll
  int left_ = 0;  // unused with wrap; kept for popups
  std::string cmd_;
  std::string msg_;
  std::string disk_note_;
  bool want_quit_ = false;
  int exit_code_ = 0;
  bool space_pending_ = false;
  timespec space_t0_{};
  bool g_pending_ = false;
  bool name_pending_ = false;
  bool save_ask_pending_ = false;
  AfterSave after_save_ = AfterSave::Stay;
  Tree tree_;
  size_t tree_sel_ = 0;
  int tree_top_ = 0;
  int tree_left_ = 0;
  bool tree_yank_pending_ = false;
  bool tree_del_pending_ = false;
  bool tree_drag_ = false;
  int tree_drag_x_ = 0;
  int tree_drag_left_ = 0;
  size_t tree_click_idx_ = static_cast<size_t>(-1);
  timespec tree_click_ts_{};
  std::string yank_toast_;
  timespec yank_toast_ts_{};
  bool tree_rename_ = false;
  std::string tree_input_;
  Finder finder_;
  size_t find_sel_ = 0;
  int find_top_ = 0;
  size_t find_click_idx_ = static_cast<size_t>(-1);
  timespec find_click_ts_{};
  int find_preview_off_ = 0;
  size_t find_preview_sel_ = static_cast<size_t>(-1);
  Shell shell_;
  int shell_sel_ay_ = -1;
  int shell_sel_ax_ = 0;
  int shell_sel_by_ = -1;
  int shell_sel_bx_ = 0;
  bool shell_drag_ = false;
  bool splash_ = true;
  bool want_scratch_ = false;  // :n empty buffer, not idle splash
  bool sel_on_ = false;
  bool sel_line_ = false;
  size_t sel_row_ = 0;
  size_t sel_col_ = 0;
  bool mouse_drag_ = false;
  std::string reg_;
  bool reg_line_ = false;
  struct UndoFrame {
    std::vector<std::string> lines;
    bool dirty = false;
    size_t row = 0;
    size_t col = 0;
    std::string reg;
    bool reg_line = false;
  };
  std::vector<UndoFrame> undo_;
  std::vector<UndoFrame> redo_;
  std::vector<char> git_marks_;
  std::string git_path_;
  uint64_t git_rev_ = static_cast<uint64_t>(-1);
  Agent agent_;
  int agent_sel_a_ = -1;
  int agent_sel_b_ = -1;
  bool agent_drag_ = false;
  bool agent_prompt_ = true;
  bool agent_follow_ = true;
  std::string agent_hint_;
  std::string agent_queue_;

  struct SubstHit {
    std::string path;
    int line = 0;  // 1-based
    std::string before;
    std::string after;
  };
  std::string subst_pat_;
  std::string subst_rep_;
  bool subst_global_ = false;
  bool subst_project_ = false;
  std::vector<SubstHit> subst_hits_;
  int subst_top_ = 0;

  DiffView diff_;
  int diff_top_ = 0;
  int diff_left_ = 0;
  int diff_file_top_ = 0;
  int diff_commit_top_ = 0;
  int diff_sel_a_ = -1;
  int diff_sel_b_ = -1;
  bool diff_drag_ = false;
  bool diff_drag_left_ = true;
  size_t diff_click_idx_ = static_cast<size_t>(-1);
  timespec diff_click_ts_{};
  Tags tags_;
  struct Jump {
    std::string path;
    size_t row = 0;
    size_t col = 0;
  };
  std::vector<Jump> jumps_;
  size_t hl_row_ = 0;
  size_t hl_col_ = 0;
  size_t hl_len_ = 0;
  mutable std::vector<int> wrap_ns_;
  mutable std::vector<int> wrap_off_;
  mutable int wrap_w_ = -1;
  mutable int wrap_indent_ = -1;
  mutable uint64_t wrap_rev_ = static_cast<uint64_t>(-1);
  std::string search_;
  bool search_fwd_ = true;
  bool search_word_ = false;
  struct SavedBuf {
    Buffer buf;
    size_t row = 0;
    size_t col = 0;
    int top = 0;
    int curswant = 0;
  };
  std::vector<SavedBuf> bufs_;
  int count_ = 0;
  char op_pending_ = 0;
  bool inner_pending_ = false;
  struct LastChange {
    char kind = 0;  // x ~ d c y > < g p i  (0 = none)
    char op = 0;    // d/c/y for word; inner flag
    bool inner = false;
    bool sel = false;
    bool sel_line = false;
    int count = 1;
    std::string text;  // insert / paste
    bool linewise = false;
  };
  LastChange last_;
  std::string insert_rec_;
  char insert_from_ = 0;
  std::vector<std::string> complete_cands_;
  size_t complete_a_ = 0;
  size_t complete_n_ = 0;
  bool split_ = false;
  int pane_ = 0;  // 0 left, 1 right
  SavedBuf other_;
  bool other_live_ = false;
  struct TabHit {
    int x0 = 0;
    int x1 = 0;
    size_t idx = static_cast<size_t>(-1);  // bufs_ index; -1 = current
  };
  std::vector<TabHit> tab_hits_;
  int help_top_ = 0;
  timespec pomo_t0_{};
  timespec disk_t0_{};
};
