# Makefile for a language implementation (compiler / interpreter / VM).
# Copy to the project root, then rename PROJ, SRCS, and adjust targets.
# Works with GNU make 4.x; recipes assume a POSIX shell.

# ---- project ----------------------------------------------------------------
PROJ      := aegir
VERSION   := 0.1.0
PREFIX    ?= /usr/local
DESTDIR   ?=
BUILDDIR  ?= build
CONFIG    ?= release

CC        ?= cc
AR        ?= ar
INSTALL   ?= install
RM        ?= rm -f

# ---- layout -----------------------------------------------------------------
SRCDIR    := src
INCDIR    := include
TESTDIR   := tests
FUZZDIR   := fuzz
EXAMPLEDIR:= examples

# Explicit groups read better than one giant wildcard in a compiler.
LEXER_SRCS  := $(wildcard $(SRCDIR)/lexer/*.c)
PARSER_SRCS := $(wildcard $(SRCDIR)/parser/*.c)
SEMA_SRCS   := $(wildcard $(SRCDIR)/sema/*.c)
IR_SRCS     := $(wildcard $(SRCDIR)/ir/*.c)
CODEGEN_SRCS:= $(wildcard $(SRCDIR)/codegen/*.c)
VM_SRCS     := $(wildcard $(SRCDIR)/vm/*.c)
RT_SRCS     := $(wildcard $(SRCDIR)/runtime/*.c)
SRCS        := $(sort $(wildcard $(SRCDIR)/*.c) $(LEXER_SRCS) $(PARSER_SRCS) \
                       $(SEMA_SRCS) $(IR_SRCS) $(CODEGEN_SRCS) $(VM_SRCS) $(RT_SRCS))

# Optional generated sources (uncomment and fill in):
# GEN_DIR   := $(BUILDDIR)/$(CONFIG)/generated
# GEN_SRCS  := $(GEN_DIR)/parser.c
# GEN_TOOL  := $(BUILDDIR)/$(CONFIG)/tools/grammar-gen
# $(GEN_DIR)/parser.c: grammar.def $(GEN_TOOL)
#	@mkdir -p "$(dir $@)"
#	"$(GEN_TOOL)" -o "$@" $<
# SRCS += $(GEN_SRCS)

# ---- configuration ----------------------------------------------------------
OBJDIR    := $(BUILDDIR)/$(CONFIG)
OBJS      := $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS))
DEPS      := $(OBJS:.o=.d)
TARGET    := $(OBJDIR)/$(PROJ)

BASE_CFLAGS := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
               -Wmissing-prototypes -Wvla -Wformat=2 \
               -Werror=implicit-function-declaration -fno-common \
               -I$(INCDIR) -I$(SRCDIR)

ifeq ($(CONFIG),debug)
  CFLAGS_CFG  := -O0 -g3 -DDEBUG
  LDFLAGS_CFG :=
  SAN_FLAGS   :=
else ifeq ($(CONFIG),release)
  CFLAGS_CFG  := -O2 -g -DNDEBUG -fstack-protector-strong \
                 -D_FORTIFY_SOURCE=3 -ffile-prefix-map=$(CURDIR)=.
  LDFLAGS_CFG := -Wl,-z,relro,-z,now
  SAN_FLAGS   :=
else ifeq ($(CONFIG),asan)
  CFLAGS_CFG  := -O1 -g -fno-omit-frame-pointer
  LDFLAGS_CFG :=
  SAN_FLAGS   := -fsanitize=address,undefined -fno-sanitize-recover=all
else ifeq ($(CONFIG),tsan)
  CFLAGS_CFG  := -O1 -g -fno-omit-frame-pointer
  LDFLAGS_CFG :=
  SAN_FLAGS   := -fsanitize=thread
else ifeq ($(CONFIG),coverage)
  CFLAGS_CFG  := -O0 -g --coverage
  LDFLAGS_CFG := --coverage
  SAN_FLAGS   :=
else
  $(error unknown CONFIG '$(CONFIG)'; use debug, release, asan, tsan, or coverage)
endif

# User flags (CFLAGS=... on the command line) are kept and extended.
override CFLAGS  += $(BASE_CFLAGS) $(CFLAGS_CFG) $(SAN_FLAGS)
override LDFLAGS += $(LDFLAGS_CFG) $(SAN_FLAGS)

# ---- default goal -----------------------------------------------------------
.PHONY: all ## Default: build the $(CONFIG) binary
all: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p "$(dir $@)"
	@echo "  LD      $@"
	$(CC) $(LDFLAGS) -o "$@" $(OBJS) $(LDLIBS)

# Compile src/foo/bar.c -> build/<config>/src/foo/bar.o
$(OBJDIR)/%.o: %.c
	@mkdir -p "$(dir $@)"
	@echo "  CC      $<"
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c "$<" -o "$@"

-include $(DEPS)

# ---- tests ------------------------------------------------------------------
TEST_CMD ?= ./$(TESTDIR)/run-tests.sh $(TARGET)

.PHONY: test ## Run the test suite against the built binary
test: $(TARGET)
	$(TEST_CMD)

.PHONY: asan-test ## Run the test suite under AddressSanitizer + UBSan
asan-test:
	$(MAKE) CONFIG=asan test

.PHONY: tsan-test ## Run the test suite under ThreadSanitizer
tsan-test:
	$(MAKE) CONFIG=tsan test

.PHONY: coverage ## Run tests with coverage; report with gcovr if installed
coverage:
	$(MAKE) CONFIG=coverage test
	@gcovr -r . $(BUILDDIR)/coverage || true

# ---- fuzzing (libFuzzer; requires clang) -------------------------------------
FUZZERS := $(patsubst $(FUZZDIR)/%.c,$(BUILDDIR)/fuzz/%,$(wildcard $(FUZZDIR)/*.c))

$(BUILDDIR)/fuzz/%: $(FUZZDIR)/%.c $(filter-out $(SRCDIR)/main.c,$(SRCS))
	@mkdir -p "$(dir $@)"
	$(CC) $(CPPFLAGS) $(BASE_CFLAGS) -O1 -g -fsanitize=fuzzer,address,undefined \
	      "$<" $(filter-out $(SRCDIR)/main.c,$(SRCS)) $(LDLIBS) -o "$@"

.PHONY: fuzz ## Build and run short libFuzzer smoke runs
fuzz: $(FUZZERS)
	@for f in $(FUZZERS); do echo "== $$f"; "$$f" $(FUZZDIR)/corpus -runs=100000; done

# ---- quality ----------------------------------------------------------------
.PHONY: format ## Format all C sources with clang-format
format:
	clang-format -i $(shell find $(SRCDIR) $(INCDIR) $(TESTDIR) -path ./$(BUILDDIR) -prune -o -name '*.[ch]' -print 2>/dev/null)

.PHONY: tidy ## Run clang-tidy over the sources
tidy:
	clang-tidy $(SRCS) -- $(CPPFLAGS) $(CFLAGS)

.PHONY: clean ## Remove all build outputs
clean:
	$(RM) -r "$(BUILDDIR)"

.PHONY: distclean ## Alias for clean (build tree only)
distclean: clean

.PHONY: install ## Install the binary under $(DESTDIR)$(PREFIX)/bin
install: $(TARGET)
	$(INSTALL) -d "$(DESTDIR)$(PREFIX)/bin"
	$(INSTALL) -m 0755 "$(TARGET)" "$(DESTDIR)$(PREFIX)/bin/$(PROJ)"

.PHONY: uninstall ## Remove the installed binary
uninstall:
	$(RM) "$(DESTDIR)$(PREFIX)/bin/$(PROJ)"

.PHONY: dist ## Create a versioned source tarball
dist:
	tar --exclude='./$(BUILDDIR)' --exclude='./.git' -czf "$(PROJ)-$(VERSION).tar.gz" .

# ---- help -------------------------------------------------------------------
.PHONY: help ## Show this help
help:
	@echo "Usage: make [CONFIG=debug|release|asan|tsan|coverage] [target]"
	@echo ""
	@echo "Targets:"
	@awk 'BEGIN{FS="##"} /^\.PHONY: [a-zA-Z0-9_.-]+.*##/{split($$1,a," "); printf "  %-12s %s\n",a[2],$$2}' $(MAKEFILE_LIST)

.DELETE_ON_ERROR:
