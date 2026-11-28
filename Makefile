# QuotaMesh Makefile
#
#   make            build gateway, central, loadgen, ctl, skew, tests
#   make tests      build the unit tests (run with ./tests)
#   make clean

CXX      := g++
CXXFLAGS := -std=c++11 -O2 -Wall -pthread
LDFLAGS  := -pthread

# Code shared by every binary.
COMMON_OBJS := Socket.o ServerSocket.o ClientSocket.o Messages.o Config.o GCounter.o

# Shared by the two servers (gateway and central).
SERVER_OBJS := LocalLimiter.o DecisionLog.o Shutdown.o

GATEWAY_OBJS := gateway.o CrdtStore.o Gossip.o $(SERVER_OBJS) $(COMMON_OBJS)
CENTRAL_OBJS := central.o $(SERVER_OBJS) $(COMMON_OBJS)
LOADGEN_OBJS := loadgen.o $(COMMON_OBJS)
TESTS_OBJS   := tests.o LocalLimiter.o CrdtStore.o $(COMMON_OBJS)
CTL_OBJS     := ctl.o $(COMMON_OBJS)
SKEW_OBJS    := skew.o $(COMMON_OBJS)

all: gateway central loadgen ctl skew tests

gateway: $(GATEWAY_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

central: $(CENTRAL_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

loadgen: $(LOADGEN_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

tests: $(TESTS_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

ctl: $(CTL_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

skew: $(SKEW_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

# Generic rule: foo.o from foo.cpp. Every object also depends on all headers;
# over-rebuilding is cheap here and avoids stale-header bugs.
%.o: %.cpp $(wildcard *.h)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f *.o gateway central loadgen ctl skew tests

.PHONY: all clean
