# MW bootstrap Makefile — builds ONLY the mw host tool itself.
#
# IMPORTANT (see BUILD_SYSTEM.md): this is a bootstrap, not a second build
# system. MW owns the project's entire build lifecycle; this Makefile exists
# only to produce the mw binary on a host (mirrors how upstream bootstrapped
# GN). Once built, `mw` drives everything else — including future Windows
# builds via MSVC (cl.exe flags are a planned increment).
#
#   make          -> build ./mw
#   make test     -> build & run unit tests
#   make clean

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter
SRC_DIR  := src

# Automatic header dependency tracking. The previous hand-written prerequisite
# lists were incomplete (main.o did not list compile.h), so editing a header
# left stale objects linked against an old struct layout - an ODR violation
# that segfaulted at runtime (hit while adding BuildTarget fields for the
# torque link flags). -MMD -MP emits a .d per object; -include pulls them in.
DEPFLAGS := -MMD -MP

MW_LIB_SRC := $(SRC_DIR)/json.cpp $(SRC_DIR)/sha256.cpp \
              $(SRC_DIR)/manifest.cpp $(SRC_DIR)/resolve.cpp \
              $(SRC_DIR)/fingerprint.cpp $(SRC_DIR)/filehash.cpp \
              $(SRC_DIR)/cas.cpp $(SRC_DIR)/process.cpp \
              $(SRC_DIR)/codegen.cpp $(SRC_DIR)/compile.cpp
MW_LIB_OBJ := $(MW_LIB_SRC:.cpp=.o)

.PHONY: all test clean

all: mw

mw: $(MW_LIB_OBJ) $(SRC_DIR)/main.o
	$(CXX) $(CXXFLAGS) -o mw $^

%.o: %.cpp
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

mw_test: $(MW_LIB_OBJ) tests/test_mw.o
	$(CXX) $(CXXFLAGS) -o mw_test $^

tests/test_mw.o: tests/test_mw.cpp
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

test: mw_test
	./mw_test

-include $(MW_LIB_OBJ:.o=.d) $(SRC_DIR)/main.d tests/test_mw.d

clean:
	rm -f mw mw_test $(MW_LIB_OBJ) $(MW_LIB_OBJ:.o=.d) $(SRC_DIR)/main.o \
	      $(SRC_DIR)/main.d tests/test_mw.o tests/test_mw.d