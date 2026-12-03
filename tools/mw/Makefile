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
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -c $< -o $@

$(SRC_DIR)/main.o: $(SRC_DIR)/main.cpp $(SRC_DIR)/json.h $(SRC_DIR)/sha256.h \
                   $(SRC_DIR)/manifest.h $(SRC_DIR)/resolve.h $(SRC_DIR)/fingerprint.h
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -c $< -o $@

mw_test: $(MW_LIB_OBJ) tests/test_mw.o
	$(CXX) $(CXXFLAGS) -o mw_test $^

tests/test_mw.o: tests/test_mw.cpp $(MW_LIB_SRC)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -c $< -o $@

test: mw_test
	./mw_test

clean:
	rm -f mw mw_test $(MW_LIB_OBJ) $(SRC_DIR)/main.o tests/test_mw.o