CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS ?= -Isrc/include
LDFLAGS ?= -rdynamic
MAKEFLAGS += -j$(shell nproc 2>/dev/null || echo 4)

OUT = out
SRC = $(wildcard src/*.cc src/agent/*.cc)
OBJ = $(patsubst src/%.cc,$(OUT)/%.o,$(SRC))

.PHONY: all clean debug

all: coai

coai: $(OBJ)
	@echo 'ld    $@'
	@$(CXX) $(CXXFLAGS) $(CPPFLAGS) -o $@ $(OBJ) $(LDFLAGS)

$(OUT)/%.o: src/%.cc | $(OUT)
	@mkdir -p $(dir $@)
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