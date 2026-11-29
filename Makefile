# Muon — Zero-Dependency C++20 UCI Chess Engine
# Usage:
#   make                   # Optimized native release build (magic bitboards)
#   make CXX=clang++       # Build with Clang
#   make PEXT=1            # Enable BMI2 hardware PEXT sliding attacks (Intel Haswell+ / AMD Zen 3+)
#   make debug             # Debug + ASan + UBSan build for testing
#   make pgo               # Profile-guided optimization build (runs built-in bench)
#   make test              # Run canonical perft suite and node-count benchmark
#   make clean             # Remove build artifacts

TARGET   := muon
SRC_DIR  := src
OBJ_DIR  := build

CXX      ?= g++
PEXT     ?= 0
LTO      ?= 1

SRCS     := $(wildcard $(SRC_DIR)/*.cpp)
OBJS     := $(patsubst $(SRC_DIR)/%.cpp,$(OBJ_DIR)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

WARN     := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
STD      := -std=c++20
DEPFLAGS := -MMD -MP
THREADS  := -pthread

CXXFLAGS := $(STD) -O3 -march=native -DNDEBUG -fno-exceptions -fno-rtti $(WARN) $(DEPFLAGS) $(THREADS)
LDFLAGS  := $(THREADS)

ifeq ($(LTO),1)
  CXXFLAGS += -flto
  LDFLAGS  += -flto
endif

ifeq ($(PEXT),1)
  CXXFLAGS += -DMUON_USE_PEXT -mbmi2
endif

.PHONY: all release debug pgo test clean

all: release

release: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) -o $@ $(LDFLAGS)

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cpp | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR):
	@mkdir -p $(OBJ_DIR)

debug:
	@$(MAKE) --no-print-directory clean
	@$(MAKE) --no-print-directory CXX=$(CXX) PEXT=$(PEXT) LTO=0 \
		CXXFLAGS="$(STD) -O1 -g3 -fno-omit-frame-pointer -fsanitize=address,undefined -DMUON_DEBUG $(WARN) $(DEPFLAGS) $(THREADS)" \
		LDFLAGS="-fsanitize=address,undefined $(THREADS)" $(TARGET)

pgo: clean
	@echo "[Muon] Stage 1: Building instrumented binary..."
	$(MAKE) CXX=$(CXX) PEXT=$(PEXT) LTO=0 CXXFLAGS="$(STD) -O3 -march=native -DNDEBUG -fno-exceptions -fno-rtti -fprofile-generate=build/pgo $(DEPFLAGS) $(THREADS)" LDFLAGS="-fprofile-generate=build/pgo $(THREADS)" $(TARGET)
	@echo "[Muon] Stage 2: Profiling on built-in bench suite..."
	./$(TARGET) bench 10 >/dev/null
	@rm -f $(OBJS) $(TARGET)
	@echo "[Muon] Stage 3: Rebuilding with PGO feedback..."
	$(MAKE) CXX=$(CXX) PEXT=$(PEXT) LTO=$(LTO) CXXFLAGS="$(STD) -O3 -march=native -DNDEBUG -fno-exceptions -fno-rtti -fprofile-use=build/pgo -fprofile-correction $(DEPFLAGS) $(THREADS)" LDFLAGS="$(if $(filter 1,$(LTO)),-flto,) -fprofile-use=build/pgo $(THREADS)" $(TARGET)
	@rm -rf build/pgo

test: $(TARGET)
	./$(TARGET) perftsuite
	./$(TARGET) bench 8

clean:
	rm -rf $(OBJ_DIR) $(TARGET)

-include $(DEPS)
