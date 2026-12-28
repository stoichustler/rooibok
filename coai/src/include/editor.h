#pragma once

#include "agent.h"
#include "buffer.h"
#include "find.h"
#include "shell.h"
#include "term.h"
#include "tree.h"

#include <string>
#include <vector>

class Editor {
 public:
  explicit Editor(Term& term, bool splash = true);

  bool open(const std::string& path);
  int run();  // 0 ok, 1 error

 private:
  enum class Mode { Normal, Insert, Command, Tree, Find, Shell, TreeInput, Agent, Subst };

  void draw();
  void draw_splash();
  void draw_buffer();
  void draw_footer();
  void draw_command_popup();
  void draw_tree_popup();
  void draw_yank_toast();
  void draw_find_popup();
  void draw_shell_popup();
  void draw_agent();
  void draw_subst();
  bool handle_normal(int k);
  bool handle_insert(int k);
  bool handle_command(int k);
  bool handle_tree(int k);
  bool handle_tree_input(int k);
  bool handle_find(int k);
  bool handle_shell(int k);
  bool handle_agent(int k);
  bool handle_agent_mouse();
  void open_agent();
  void send_agent();
  std::vector<std::string> wrap_text(const std::string& s, int width) const;
  void open_tree();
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
  void begin_tree_input(bool rename);
  bool commit_tree_input();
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
  int gutter_width() const;
  int text_x0() const;
  int text_width() const;
  bool do_command(const std::string& cmd);
  bool quit_if_ok();
  bool begin_subst(const std::string& cmd);
  bool handle_subst(int k);
  bool apply_subst();

  Term& term_;
  Buffer buf_;
  Mode mode_ = Mode::Normal;
  size_t row_ = 0;
  size_t col_ = 0;  // byte offset
  int curswant_ = 0;  // preferred display column, like Vim w_curswant
  int top_ = 0;
  int left_ = 0;  // display-col scroll
  std::string cmd_;
  std::string msg_;
  bool want_quit_ = false;
  int exit_code_ = 0;
  bool space_pending_ = false;
  Tree tree_;
  size_t tree_sel_ = 0;
  int tree_top_ = 0;
  int tree_left_ = 0;
  bool tree_yank_pending_ = false;
  bool tree_drag_ = false;
  int tree_drag_x_ = 0;
  int tree_drag_left_ = 0;
  std::string yank_toast_;
  bool tree_rename_ = false;
  std::string tree_input_;
  Finder finder_;
  size_t find_sel_ = 0;
  int find_top_ = 0;
  Shell shell_;
  bool splash_ = true;
  bool sel_on_ = false;
  bool sel_line_ = false;
  size_t sel_row_ = 0;
  size_t sel_col_ = 0;
  bool mouse_drag_ = false;
  Agent agent_;
  int agent_sel_a_ = -1;
  int agent_sel_b_ = -1;
  bool agent_drag_ = false;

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
};
