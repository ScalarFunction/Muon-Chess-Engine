# Muon 1.1D — Zero-Dependency C++20 Classical UCI Chess Engine
# Portable across Linux & macOS (x86_64 and Apple Silicon ARM64) with g++ or clang++.
#
# Usage:
#   make -j                # Optimized native release build (-O3 -march=native -flto)
#   make CXX=clang++ -j    # Build with Clang / Apple Clang
#   make PEXT=1 -j         # Enable hardware BMI2 PEXT on x86_64 (Intel Haswell+ / AMD Zen 3+)
#   make debug -j          # Debug + ASan + UBSan + runtime bitboard/Zobrist integrity asserts
#   make pgo               # Profile-Guided Optimization build using built-in bench suite
#   make test              # Run canonical 6-position FIDE perftsuite + deterministic bench
#   make clean             # Remove build artifacts

TARGET   := muon
SRC_DIR  := src
OBJ_DIR  := build

CXX      ?= g++
PEXT     ?= 0
LTO      := 1
ARCH     := -march=native

UNAME_S  := $(shell uname -s 2>/dev/null || echo Unknown)
UNAME_M  := $(shell uname -m 2>/dev/null || echo Unknown)
CXX_VER  := $(shell $(CXX) --version 2>/dev/null | head -n 1)

SRCS     := $(sort $(wildcard $(SRC_DIR)/*.cpp))
OBJS     := $(patsubst $(SRC_DIR)/%.cpp,$(OBJ_DIR)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

WARN     := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
STD      := -std=c++20
DEPFLAGS := -MMD -MP
THREADS  := -pthread

CXXFLAGS := $(STD) -O3 $(ARCH) -DNDEBUG -fno-exceptions -fno-rtti $(WARN) $(DEPFLAGS) $(THREADS)
LDFLAGS  := $(THREADS)

ifeq ($(LTO),1)
  ifneq (,$(findstring clang,$(CXX_VER)))
    CXXFLAGS += -flto
    LDFLAGS  += -flto
  else
    CXXFLAGS += -flto=auto
    LDFLAGS  += -flto=auto
  endif
endif

# Only pass x86 BMI2 flags when targeting x86_64/amd64; ARM64 falls back safely to Magic Bitboards
ifeq ($(PEXT),1)
  ifneq (,$(filter $(UNAME_M),x86_64 amd64))
    CXXFLAGS += -DMUON_USE_PEXT -mbmi2
  endif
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
	@$(MAKE) --no-print-directory CXX="$(CXX)" PEXT="$(PEXT)" LTO=0 \
		CXXFLAGS="$(STD) -O1 -g3 -fno-omit-frame-pointer -fsanitize=address,undefined -DMUON_DEBUG $(WARN) $(DEPFLAGS) $(THREADS)" \
		LDFLAGS="-fsanitize=address,undefined $(THREADS)" $(TARGET)

pgo: clean
	@echo "[Muon] Stage 1: Building instrumented binary..."
	$(MAKE) CXX="$(CXX)" PEXT="$(PEXT)" LTO=0 \
		CXXFLAGS="$(STD) -O3 $(ARCH) -DNDEBUG -fno-exceptions -fno-rtti -fprofile-generate=build/pgo $(DEPFLAGS) $(THREADS)" \
		LDFLAGS="-fprofile-generate=build/pgo $(THREADS)" $(TARGET)
	@echo "[Muon] Stage 2: Profiling on built-in bench suite..."
	./$(TARGET) bench 11 >/dev/null
	@rm -f $(OBJS) $(TARGET)
	@echo "[Muon] Stage 3: Rebuilding with PGO feedback..."
	$(MAKE) CXX="$(CXX)" PEXT="$(PEXT)" LTO="$(LTO)" \
		CXXFLAGS="$(STD) -O3 $(ARCH) -DNDEBUG -fno-exceptions -fno-rtti -fprofile-use=build/pgo -fprofile-correction $(DEPFLAGS) $(THREADS)" \
		LDFLAGS="$(if $(filter 1,$(LTO)),-flto,) -fprofile-use=build/pgo $(THREADS)" $(TARGET)
	@rm -rf build/pgo

test: $(TARGET)
	./$(TARGET) perftsuite
	./$(TARGET) bench 10

clean:
	rm -rf $(OBJ_DIR) $(TARGET)

-include $(DEPS)
