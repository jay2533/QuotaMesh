# QuotaMesh Makefile
#
#   make            build gateway, central, loadgen, tests
#   make tests      build the unit tests (run with ./tests)
#   make clean

CXX      := g++
CXXFLAGS := -std=c++11 -O2 -Wall -pthread
LDFLAGS  := -pthread

# Code shared by every binary.
COMMON_OBJS := Socket.o ServerSocket.o ClientSocket.o Messages.o Config.o

# Shared by the two servers (gateway and central).
SERVER_OBJS := LocalLimiter.o DecisionLog.o Shutdown.o

GATEWAY_OBJS := gateway.o $(SERVER_OBJS) $(COMMON_OBJS)
CENTRAL_OBJS := central.o $(SERVER_OBJS) $(COMMON_OBJS)
LOADGEN_OBJS := loadgen.o $(COMMON_OBJS)
TESTS_OBJS   := tests.o LocalLimiter.o GCounter.o CrdtStore.o $(COMMON_OBJS)

all: gateway central loadgen tests

gateway: $(GATEWAY_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^

central: $(CENTRAL_OBJS)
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
	rm -f *.o gateway central loadgen tests

.PHONY: all clean
