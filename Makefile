# QuotaMesh Makefile
#
#   make            build gateway, loadgen, tests
#   make tests      build the unit tests (run with ./tests)
#   make clean
#
# Targets "central" will be added when the central counter server exists.

CXX      := g++
CXXFLAGS := -std=c++11 -O2 -Wall -pthread
LDFLAGS  := -pthread

# Code shared by every binary.
COMMON_OBJS := Socket.o ServerSocket.o ClientSocket.o Messages.o Config.o

GATEWAY_OBJS := gateway.o LocalLimiter.o $(COMMON_OBJS)
LOADGEN_OBJS := loadgen.o $(COMMON_OBJS)
TESTS_OBJS   := tests.o LocalLimiter.o $(COMMON_OBJS)

all: gateway loadgen tests

gateway: $(GATEWAY_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

loadgen: $(LOADGEN_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

tests: $(TESTS_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

# Generic rule: foo.o from foo.cpp. Every object also depends on all headers;
# over-rebuilding is cheap here and avoids stale-header bugs.
%.o: %.cpp $(wildcard *.h)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f *.o gateway loadgen tests

.PHONY: all clean
