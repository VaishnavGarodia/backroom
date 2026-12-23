CXX      ?= clang++
OPT      ?= -O2
CXXFLAGS ?= -std=c++20 $(OPT) -pthread -Wall -Wextra -Wpedantic
BUILD    := build

LIB_OBJS  := $(patsubst %.cpp,$(BUILD)/obj/%.o,$(sort $(wildcard src/*/*.cpp)))
TEST_OBJS := $(patsubst %.cpp,$(BUILD)/obj/%.o,$(sort $(wildcard tests/*.cpp)))
TOOLS     := $(patsubst tools/%.cpp,$(BUILD)/%,$(sort $(wildcard tools/*.cpp)))

.PHONY: all test tools replay verify-evaluator toy-check buckets bucket-check verify-index tree-size buckets-small trainer-check table clean

all: $(BUILD)/tests tools

tools: $(TOOLS)

# `make train` for build/train, and so on.
$(notdir $(TOOLS)): %: $(BUILD)/%
.PHONY: $(notdir $(TOOLS))

$(BUILD)/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -Isrc -Itests -MMD -MP -c $< -o $@

$(BUILD)/tests: $(TEST_OBJS) $(LIB_OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(TOOLS): $(BUILD)/%: $(BUILD)/obj/tools/%.o $(LIB_OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

.SECONDARY:
-include $(shell find $(BUILD)/obj -name '*.d' 2>/dev/null)

# The tests, split over TEST_JOBS programs running side by side.
TEST_JOBS ?= 4
test: $(BUILD)/tests
	@seq 0 $$(($(TEST_JOBS) - 1)) | xargs -P $(TEST_JOBS) -I{} ./$(BUILD)/tests {} $(TEST_JOBS)

# Replays the published Pluribus hands (data/5H1AI_logs, see docs/papers.md).
replay: $(BUILD)/replay_logs
	./$(BUILD)/replay_logs data/5H1AI_logs

# Compares the evaluator with the slow reference on every 7-card hand.
verify-evaluator: $(BUILD)/verify_evaluator
	./$(BUILD)/verify_evaluator

# Trains the toy games and compares the result with the known Kuhn value and
# OpenSpiel's curves (reference/openspiel_mccfr.csv). Takes a few minutes.
toy-check: $(BUILD)/toy_convergence
	./$(BUILD)/toy_convergence --check reference/openspiel_mccfr.csv

# Builds the card-bucket tables into tables/ (about 15 minutes on ten cores).
buckets: $(BUILD)/build_buckets
	@mkdir -p tables
	./$(BUILD)/build_buckets --round flop --restarts 5
	./$(BUILD)/build_buckets --round turn --restarts 3
	./$(BUILD)/build_buckets --round river --restarts 3 --sample 10000000

# Spot checks on the tables: draws and made hands of equal strength are apart.
bucket-check: $(BUILD)/bucket_check
	./$(BUILD)/bucket_check tables

# Enumerates every hand to check the indexer is one-to-one (several minutes).
verify-index: $(BUILD)/verify_hand_index
	./$(BUILD)/verify_hand_index

# Counts the betting tree of the paper menu and the memory it needs (2 minutes).
tree-size: $(BUILD)/tree_size
	./$(BUILD)/tree_size --menu menus/paper.menu

# Small bucket tables (20 per round) for laptop-sized training runs.
buckets-small: $(BUILD)/build_buckets
	@mkdir -p tables20
	./$(BUILD)/build_buckets --round flop --buckets 20 --out tables20
	./$(BUILD)/build_buckets --round turn --buckets 20 --out tables20
	./$(BUILD)/build_buckets --round river --buckets 20 --sample 5000000 --out tables20

# A check of the whole trainer: trains a three-player game with 20 buckets a round, then
# plays the last checkpoint against earlier ones (about 15 minutes; needs
# `make buckets-small` first).
CHECK_RUN := checkpoints/check3
CHECK_FLAGS := --players 3 --tables tables20
trainer-check: $(BUILD)/train $(BUILD)/compare
	rm -rf $(CHECK_RUN)
	./$(BUILD)/train --out $(CHECK_RUN) $(CHECK_FLAGS) --iterations 40000000 --checkpoints 8 --milestones 8 --strategy-interval 100
	./$(BUILD)/compare $(CHECK_FLAGS) --require-win yes --a $(CHECK_RUN)/checkpoint_40000000.checkpoint --b $(CHECK_RUN)/checkpoint_5000000.checkpoint
	./$(BUILD)/compare $(CHECK_FLAGS) --require-win yes --a $(CHECK_RUN)/checkpoint_40000000.checkpoint --b $(CHECK_RUN)/checkpoint_15000000.checkpoint
	./$(BUILD)/compare $(CHECK_FLAGS) --require-win yes --a $(CHECK_RUN)/checkpoint_15000000.checkpoint --b $(CHECK_RUN)/checkpoint_5000000.checkpoint

# The browser table, for local use: any players, everything visible.
table: $(BUILD)/table_server
	python3 web/server.py

clean:
	rm -rf $(BUILD)
