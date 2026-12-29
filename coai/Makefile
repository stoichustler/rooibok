CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS ?= -Isrc/include
LDFLAGS ?= -rdynamic

OUT = out
SRC = src/main.cc src/debug.cc src/theme.cc src/utf8.cc src/term.cc src/buffer.cc src/tree.cc src/find.cc src/shell.cc src/filetype.cc src/syntax.cc src/agent.cc src/diff.cc src/tags.cc src/indent.cc src/editor.cc
OBJ = $(patsubst src/%.cc,$(OUT)/%.o,$(SRC))

.PHONY: all clean debug

all: coai

coai: $(OBJ)
	@echo 'ld    $@'
	@$(CXX) $(CXXFLAGS) $(CPPFLAGS) -o $@ $(OBJ) $(LDFLAGS)

$(OUT)/%.o: src/%.cc | $(OUT)
	@echo 'cc    $*.o'
	@$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c -o $@ $< || { printf '\n'; exit 1; }
	@$(CXX) $(CXXFLAGS) $(CPPFLAGS) -MM -MT $@ src/$*.cc > $(OUT)/$*.d

-include $(OBJ:.o=.d)

$(OUT):
	@mkdir -p $(OUT)

debug:
	$(MAKE) clean
	$(MAKE) CXXFLAGS="-std=c++17 -O0 -g -Wall -Wextra -Wpedantic -fno-omit-frame-pointer" CPPFLAGS="-Isrc/include" LDFLAGS="-rdynamic"

clean:
	@echo 'clean out.'
	@rm -rf $(OUT) coai