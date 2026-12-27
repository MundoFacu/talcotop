VERSION := 1.2.0
PREFIX ?= /usr/local
B ?= build
CXX ?= g++
CXXFLAGS ?= -O2
FLAGS := -std=c++20 -Wall -Wextra -D_GNU_SOURCE -DVERSION='"$(VERSION)"' -pthread -MMD -MP
OBJ := $(patsubst src/%.cpp,$(B)/%.o,$(wildcard src/*.cpp))
BIN := $(DESTDIR)$(PREFIX)/bin/talcotop

all: $(B)/talcotop

$(B)/talcotop: $(OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS) -pthread -ldl

$(B)/%.o: src/%.cpp Makefile
	@mkdir -p $(B)
	$(CXX) $(FLAGS) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

# Copy and rename, so a running talcotop is not in the way.
install: all
	install -Dm755 $(B)/talcotop $(BIN).new
	mv -f $(BIN).new $(BIN)

# Optional: lets normal users see CPU watts where only root can read them. See the README first.
setcap:
	setcap cap_dac_read_search=ep $(BIN)

uninstall:
	rm -f $(BIN)

test: all
	python3 tests/run.py $(B)/talcotop

clean:
	rm -f $(B)/*.o $(B)/*.d $(B)/talcotop

-include $(OBJ:.o=.d)
.PHONY: all install setcap uninstall test clean
