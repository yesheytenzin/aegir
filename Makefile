# Aegir M1 compiler build.
#
# Common invocations:
#   make                     # build build/release/lang (default)
#   make CONFIG=debug        # build build/debug/lang
#   make CONFIG=asan         # build build/asan/lang (ASan + UBSan)
#   make test                # build $(CONFIG) binary and run conformance suite
#   make unit                # build and run host unit tests
#   make run FILE=examples/hello.agr
#   make clean               # remove build/$(CONFIG)
#   make distclean           # remove all build/
#   make help                # show targets

CC ?= cc
PYTHON ?= python3
CONFIG ?= release

CFLAGS ?= -std=c11
CPPFLAGS += -Isrc -D_POSIX_C_SOURCE=200809L

PROJECT_CFLAGS := -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
	-Wcast-qual -Wstrict-prototypes -Wmissing-prototypes -Wvla \
	-Wformat=2 -fno-common -Werror=implicit-function-declaration -Werror

ifeq ($(CONFIG),debug)
CONFIG_CFLAGS := -O0 -g3 -DDEBUG
CONFIG_LDFLAGS :=
else ifeq ($(CONFIG),release)
CONFIG_CFLAGS := -O2 -g -DNDEBUG -fstack-protector-strong \
	-D_FORTIFY_SOURCE=3 -ffile-prefix-map=$(CURDIR)=.
CONFIG_LDFLAGS := -Wl,-z,relro,-z,now
else ifeq ($(CONFIG),asan)
CONFIG_CFLAGS := -O1 -g -DDEBUG -fno-omit-frame-pointer \
	-fsanitize=address,undefined -fno-sanitize-recover=all
CONFIG_LDFLAGS := -fsanitize=address,undefined
else
$(error unknown CONFIG '$(CONFIG)' (expected debug, release, or asan))
endif

OBJDIR := build/$(CONFIG)
BIN := $(OBJDIR)/lang

SRCS := $(sort $(wildcard src/*.c) $(wildcard src/*/*.c))
OBJS := $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)
LIB_OBJS := $(filter-out $(OBJDIR)/src/main.o,$(OBJS))

UNIT_SRCS := $(sort $(wildcard tests/unit/*.c))
UNIT_OBJS := $(patsubst tests/unit/%.c,$(OBJDIR)/tests/unit/%.o,$(UNIT_SRCS))
UNIT_DEPS := $(UNIT_OBJS:.o=.d)
UNIT_BIN := $(OBJDIR)/unit_tests

COMPILE = $(CC) $(CPPFLAGS) $(CFLAGS) $(CONFIG_CFLAGS) $(PROJECT_CFLAGS) \
	-MMD -MP -c
LINK = $(CC) $(CFLAGS) $(CONFIG_CFLAGS) $(LDFLAGS) $(CONFIG_LDFLAGS)

.DELETE_ON_ERROR:
.PHONY: all debug release asan run test unit spec-check clean distclean help

all: $(BIN) ## Build the compiler binary for $(CONFIG)

$(BIN): $(OBJS)
	@mkdir -p "$(dir $@)"
	$(LINK) -o "$@" $(OBJS) $(LDLIBS)

$(OBJDIR)/%.o: %.c
	@mkdir -p "$(dir $@)"
	$(COMPILE) "$<" -o "$@"

debug: ## Build the debug configuration
	@$(MAKE) CONFIG=debug all

release: ## Build the release configuration
	@$(MAKE) CONFIG=release all

asan: ## Build the ASan/UBSan configuration
	@$(MAKE) CONFIG=asan all

run: $(BIN) ## Build and run a file (default examples/hello.agr; override FILE=...)
	"$(BIN)" run "$(if $(FILE),$(FILE),examples/hello.agr)"

spec-check: $(BIN) ## Validate spec/feature/grammar/diagnostic/simplicity gates
	"$(PYTHON)" tools/spec-check/check_spec.py --lang "$(BIN)"

test: spec-check $(BIN) ## Build, run spec-check, and run conformance tests
	tests/run-tests.sh "$(BIN)"

unit: $(UNIT_BIN) ## Build and run host-side unit tests
	"$(UNIT_BIN)"

$(UNIT_BIN): $(UNIT_OBJS) $(LIB_OBJS)
	@mkdir -p "$(dir $@)"
	$(LINK) -o "$@" $(UNIT_OBJS) $(LIB_OBJS) $(LDLIBS)

$(OBJDIR)/tests/unit/%.o: tests/unit/%.c
	@mkdir -p "$(dir $@)"
	$(COMPILE) "$<" -o "$@"

clean: ## Remove build artifacts for $(CONFIG)
	rm -rf "$(OBJDIR)"

distclean: ## Remove all build artifacts
	rm -rf build

help: ## Show this help text
	@awk 'BEGIN { FS = ":.*## " } /^[a-zA-Z0-9_-]+:.*## / { printf "  %-12s %s\n", $$1, $$2 }' Makefile

-include $(DEPS) $(UNIT_DEPS)
