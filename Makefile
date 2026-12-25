# Aegir M4 compiler, runtime, tooling, verification, and release build.
#
# Common invocations:
#   make                     # build build/release/aegir (default)
#   make CONFIG=debug        # build build/debug/aegir
#   make CONFIG=asan         # build build/asan/aegir (ASan + UBSan)
#   make test                # spec-check + VM/ref/native conformance + FFI + goldens + optimizer + properties
#   make unit                # build and run host unit tests
#   make fuzz                # build and smoke-run libFuzzer targets (clang)
#   make property            # deterministic random-program property tests
#   make mutation            # deterministic conformance mutation harness + self-tests
#   make mutation-full       # full-corpus mutation harness (nightly/optional)
#   make bench               # transitional release benchmarks vs C/Rust + compile budgets
#   make bench-realworld     # measure the real-world programs (Aegir, C, Rust, Go)
#   make bench-strict        # enforce production runtime targets and compile budgets
#   make tsan-test           # concurrency suite under ThreadSanitizer
#   make run FILE=examples/tour/hello.agr
#   make clean               # remove build/$(CONFIG)
#   make distclean           # remove all build/
#   make help                # show targets

CC ?= cc
AR ?= ar
PYTHON ?= python3
CONFIG ?= release
ROOT := $(CURDIR)

CFLAGS ?= -std=c11
CPPFLAGS += -Isrc -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE=1 \
	-DAEGIR_VERSION='"$(shell cat VERSION)"'
LDLIBS += -pthread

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
CONFIG_CFLAGS := -O1 -g -DDEBUG -DAEGIR_CONFIG_ASAN=1 -fno-omit-frame-pointer \
	-fsanitize=address,undefined -fno-sanitize-recover=all
CONFIG_LDFLAGS := -fsanitize=address,undefined
else ifeq ($(CONFIG),tsan)
CONFIG_CFLAGS := -O1 -g -DDEBUG -DAEGIR_CONFIG_TSAN=1 -fno-omit-frame-pointer \
	-fsanitize=thread
CONFIG_LDFLAGS := -fsanitize=thread
else
$(error unknown CONFIG '$(CONFIG)' (expected debug, release, asan, or tsan))
endif

# The native backend links sanitizer builds without the compiler driver, so it
# needs the full paths of the sanitizer runtimes (bare -l names with clang).
sanitizer_lib = $(or $(filter /%,$(shell $(CC) -print-file-name=lib$(1).so)),-l$(1))
ifneq ($(filter asan tsan,$(CONFIG)),)
CPPFLAGS += -DAEGIR_SANITIZER_LIB='"$(call sanitizer_lib,$(CONFIG))"' \
	-DAEGIR_UBSAN_LIB='"$(call sanitizer_lib,ubsan)"'
endif

# librt.a must link without libgcc's out-of-line atomic helpers.
ifneq ($(findstring aarch64,$(shell $(CC) -dumpmachine)),)
PROJECT_CFLAGS += -mno-outline-atomics
endif

OBJDIR := build/$(CONFIG)
BIN := $(OBJDIR)/aegir
LIBRT := $(OBJDIR)/librt.a

SRCS := $(sort $(wildcard src/*.c) $(wildcard src/*/*.c))
OBJS := $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)
LIB_OBJS := $(filter-out $(OBJDIR)/src/main.o,$(OBJS))

UNIT_SRCS := $(sort $(wildcard tests/unit/*.c))
UNIT_OBJS := $(patsubst tests/unit/%.c,$(OBJDIR)/tests/unit/%.o,$(UNIT_SRCS))
UNIT_DEPS := $(UNIT_OBJS:.o=.d)
UNIT_BIN := $(OBJDIR)/unit_tests
SECURITY_HARNESS := $(OBJDIR)/security_harness
SECURITY_HARNESS_DEPS := $(OBJDIR)/tests/security/harness.d

COMPILE = $(CC) $(CPPFLAGS) $(CFLAGS) $(CONFIG_CFLAGS) $(PROJECT_CFLAGS) \
	-MMD -MP -c
LINK = $(CC) $(CFLAGS) $(CONFIG_CFLAGS) $(LDFLAGS) $(CONFIG_LDFLAGS)

.DELETE_ON_ERROR:
.PHONY: all debug release asan tsan run test test-vm test-native unit spec-check \
	fuzz property mutation mutation-full golden-check optimizer-test test-ffi bench bench-report bench-strict tsan-test clean distclean help native-backend-test native-arm64-test \
	verify security debug-test gate ci-local release-dry-run tools-test lsp-test docs-test \
	stage0 stage1 stage2 fixpoint bootstrap selfhost-test stage0-update-pin \
	bench-realworld realworld-test compat-test fix-test agent-test onboarding-test lint-check platform-test release-test index index-check

all: $(BIN) $(LIBRT) ## Build the compiler binary and runtime library for $(CONFIG)

$(BIN): $(OBJS)
	@mkdir -p "$(dir $@)"
	$(LINK) -o "$@" $(OBJS) $(LDLIBS)
	@ln -sfn aegir "$(OBJDIR)/lang" # former command name

$(LIBRT): $(OBJDIR)/src/runtime/rt.o
	@mkdir -p "$(dir $@)"
	$(AR) rcs "$@" "$<"

$(OBJDIR)/%.o: %.c
	@mkdir -p "$(dir $@)"
	$(COMPILE) "$<" -o "$@"

debug: ## Build the debug configuration
	@$(MAKE) CONFIG=debug all

release: ## Build the release configuration
	@$(MAKE) CONFIG=release all

asan: ## Build the ASan/UBSan configuration
	@$(MAKE) CONFIG=asan all

tsan: ## Build the TSan configuration
	@$(MAKE) CONFIG=tsan all

run: $(BIN) ## Build and run a file (default examples/tour/hello.agr; override FILE=...)
	"$(BIN)" run "$(if $(FILE),$(FILE),examples/tour/hello.agr)"

spec-check: $(BIN) ## Validate spec/feature/grammar/diagnostic/simplicity gates
	"$(PYTHON)" tools/spec-check/check_spec.py --lang "$(BIN)" --docs
	"$(PYTHON)" tools/complexity-report.py --check

test: spec-check $(BIN) $(LIBRT) $(SECURITY_HARNESS) ## Run full M5 gates (parity, FFI, goldens, optimizer, properties, verify, security, debug, examples, tools, LSP, compat, fix, agent, docs)
	tests/run-tests.sh --ref --native "$(BIN)"
	tests/ffi/run-ffi-tests.sh "$(BIN)"
	tests/golden/check-goldens.sh "$(BIN)"
	tests/optimizer/run-optimizer-tests.sh "$(BIN)"
	tests/properties/run-properties.sh "$(BIN)"
	tests/verify/run-verify-tests.sh "$(BIN)"
	scripts/check-forbidden.sh
	tests/security/run-security-tests.sh "$(BIN)" "$(SECURITY_HARNESS)"
	tests/debug/run-debug-tests.sh "$(BIN)"
	tests/examples/run-examples.sh "$(BIN)"
	"$(PYTHON)" tests/examples/run_projects.py "$(BIN)"
	"$(PYTHON)" tools/bench/run_realworld.py --aegir "$(BIN)" --check
	tests/tools/run_tool_tests.sh "$(BIN)"
	tests/lsp/run-lsp-tests.sh "$(BIN)"
	tests/compat/run_compat_tests.sh "$(BIN)"
	tests/tools/run_fix_tests.sh "$(BIN)"
	"$(PYTHON)" tests/agent/run_agent_tests.py "$(BIN)"
	"$(BIN)" test tests/stdlib tests/conformance/stdlib
	"$(BIN)" test --docs
	"$(BIN)" doc --check
	scripts/check-docs.sh

test-vm: $(BIN) ## Run VM conformance suite with reference differential
	tests/run-tests.sh --ref "$(BIN)"

test-native: $(BIN) $(LIBRT) ## Run native+VM+reference conformance differential
	tests/run-tests.sh --ref --native "$(BIN)"

test-ffi: $(BIN) $(LIBRT) ## Run native FFI interop tests
	tests/ffi/run-ffi-tests.sh "$(BIN)"

golden-check: $(BIN) ## Check deterministic IR/C golden snapshots
	tests/golden/check-goldens.sh "$(BIN)"

optimizer-test: $(BIN) $(LIBRT) ## Run optimizer equivalence and trap-preservation tests across engines/modes
	tests/optimizer/run-optimizer-tests.sh "$(BIN)"

property: $(BIN) $(LIBRT) ## Run deterministic random-program property tests
	tests/properties/run-properties.sh "$(BIN)"

mutation: $(BIN) ## Run deterministic conformance mutation harness and harness self-tests
	LANG_BIN="$(BIN)" "$(PYTHON)" tests/mutation/test_harness.py "$(BIN)"
	tests/mutation/run-mutation-tests.sh "$(BIN)" $(MUTATION_FLAGS)

mutation-full: ## Run full-corpus deterministic mutation harness and self-tests
	@$(MAKE) mutation MUTATION_FLAGS=--full

verify: $(BIN) ## Run aegir verify contract/annotation/solver/cache tests
	tests/verify/run-verify-tests.sh "$(BIN)"

security: $(BIN) $(SECURITY_HARNESS) ## Run adversarial/security regression suite and forbidden-call scan
	scripts/check-forbidden.sh
	tests/security/run-security-tests.sh "$(BIN)" "$(SECURITY_HARNESS)"
	"$(PYTHON)" tools/docs/check_stdlib_dag.py

debug-test: $(BIN) ## Run debug-info/gdb/timing/JSON-diagnostic tests
	tests/debug/run-debug-tests.sh "$(BIN)"

examples: $(BIN) $(LIBRT) ## Run all example programs through the conformance harness
	tests/examples/run-examples.sh "$(BIN)"
	"$(PYTHON)" tests/examples/run_projects.py "$(BIN)"

docs-check: ## Check required docs and relative markdown links
	scripts/check-docs.sh

lint-check: $(BIN) ## Lint every valid Aegir source in the repository
	scripts/check-lint.sh "$(BIN)"

docs-test: $(BIN) ## Validate generated stdlib docs and execute doc examples
	"$(BIN)" doc --check
	"$(BIN)" test --docs

tools-test: $(BIN) ## Run CLI/tool/package/cache/tree-sitter tests
	tests/tools/run_tool_tests.sh "$(BIN)"

lsp-test: $(BIN) ## Run LSP JSON-RPC/UTF-16/diagnostics tests
	tests/lsp/run-lsp-tests.sh "$(BIN)"

gate: ## Run the local CI gate mirror (debug/release/asan/tsan, unit, tests, verify, fuzz, bench-strict)
	scripts/ci-local.sh

ci-local: gate ## Alias for gate

lean-check: ## Build the Lean 4 verified core proofs and audit axioms (requires lake)
	scripts/lean-check.sh

release-dry-run: ## Validate release version/changelog and reproducible tarball/checksums
	scripts/release.sh --dry-run

platform-test: ## Run platform matrix/toolchain/VM-native parity checks
	@$(MAKE) CONFIG=release all
	tests/platform/run_platform_tests.sh

release-test: ## Run reproducible release, SBOM/provenance, signing, and tamper tests
	@$(MAKE) CONFIG=release all
	tests/release/run_release_tests.sh

unit: $(UNIT_BIN) ## Build and run host-side unit tests
	"$(UNIT_BIN)"

native-backend-test: $(BIN) $(LIBRT) ## Run direct machine-code backend tests
	tests/tools/run_native_backend_tests.sh "$(BIN)"

native-arm64-test: $(BIN) $(LIBRT) ## Run ARM64 machine-code programs under QEMU and compare with x86-64
	tests/native_arm64/run_native_arm64_tests.sh "$(BIN)"

# libFuzzer targets (clang -fsanitize=fuzzer,address,undefined).
FUZZ_CC ?= clang
FUZZ_DIR := build/fuzz
FUZZ_SRCS := $(filter-out src/main.c,$(SRCS))
FUZZ_OBJS := $(patsubst %.c,$(FUZZ_DIR)/obj/%.o,$(FUZZ_SRCS))
FUZZ_DEPS := $(FUZZ_OBJS:.o=.d)
FUZZ_FLAGS := -std=c11 -O1 -g -Isrc -D_POSIX_C_SOURCE=200809L \
	-D_DEFAULT_SOURCE=1 -DAEGIR_VERSION='"$(shell cat VERSION)"' \
	-fno-omit-frame-pointer -fsanitize=fuzzer-no-link,address,undefined \
	-fno-sanitize-recover=all -Wall -Wextra -Wpedantic -Wshadow \
	-Wconversion -Wcast-qual -Wstrict-prototypes -Wmissing-prototypes \
	-Wno-unused-parameter -Werror
FUZZ_LINK := -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -pthread
FUZZ_TARGETS := fuzz_lexer fuzz_parser fuzz_typecheck fuzz_bytecode_load fuzz_verify_ir fuzz_pkg_manifest
FUZZ_BINS := $(addprefix $(FUZZ_DIR)/,$(FUZZ_TARGETS))

$(FUZZ_DIR)/obj/%.o: %.c
	@mkdir -p "$(dir $@)"
	$(FUZZ_CC) $(FUZZ_FLAGS) -MMD -MP -c "$<" -o "$@"

$(FUZZ_DIR)/fuzz_%: $(FUZZ_DIR)/obj/tests/fuzz/fuzz_%.o $(FUZZ_OBJS)
	@mkdir -p "$(dir $@)"
	$(FUZZ_CC) $(FUZZ_LINK) -o "$@" $^

fuzz: $(FUZZ_BINS) ## Build libFuzzer targets and run bounded smoke fuzzing
	@set -e; for t in $(FUZZ_TARGETS); do \
		echo "fuzz: $$t"; \
		rm -rf "$(FUZZ_DIR)/corpus/$$t"; \
		mkdir -p "$(FUZZ_DIR)/corpus"; \
		cp -r "tests/fuzz/corpus/$$t" "$(FUZZ_DIR)/corpus/$$t"; \
		"$(FUZZ_DIR)/$$t" -verbosity=0 -timeout=5 -max_len=4096 -runs=150 \
			"$(FUZZ_DIR)/corpus/$$t"; \
	done
	@echo "fuzz: OK"

bench: release ## Run release runtime benchmarks vs C/Rust and compile-time budgets
	"$(PYTHON)" tools/bench/run_bench.py --lang build/release/aegir --check --compile

bench-report: release ## Report release benchmark timings without failing thresholds
	"$(PYTHON)" tools/bench/run_bench.py --lang build/release/aegir --compile

bench-strict: release ## Enforce production C/Rust runtime targets and compile budgets
	"$(PYTHON)" tools/bench/run_bench.py --lang build/release/aegir --strict --compile

bench-realworld: release ## Measure the real-world programs in Aegir, C, Rust, and Go
	"$(PYTHON)" tools/bench/run_realworld.py --aegir build/release/aegir

realworld-test: $(BIN) $(LIBRT) ## Run the real-world programs on small inputs with every engine
	"$(PYTHON)" tools/bench/run_realworld.py --aegir "$(BIN)" --check

tsan-test: ## Run concurrency conformance under ThreadSanitizer (VM and native)
	@$(MAKE) CONFIG=tsan all
	tests/run-tests.sh --native -run 'concurrency/' build/tsan/aegir

$(UNIT_BIN): $(UNIT_OBJS) $(LIB_OBJS)
	@mkdir -p "$(dir $@)"
	$(LINK) -o "$@" $(UNIT_OBJS) $(LIB_OBJS) $(LDLIBS)

$(OBJDIR)/tests/unit/%.o: tests/unit/%.c
	@mkdir -p "$(dir $@)"
	$(COMPILE) "$<" -o "$@"

$(SECURITY_HARNESS): $(OBJDIR)/tests/security/harness.o $(LIB_OBJS)
	@mkdir -p "$(dir $@)"
	$(LINK) -o "$@" $(OBJDIR)/tests/security/harness.o $(LIB_OBJS) $(LDLIBS)

$(OBJDIR)/tests/security/%.o: tests/security/%.c
	@mkdir -p "$(dir $@)"
	$(COMPILE) "$<" -o "$@"

# Self-hosting bootstrap lane. stage0 = host compiler from src/, stage1 = host
# compiles bootstrap/ through the direct native backend (--backend=native, no
# C compiler), stage2 = stage1 compiles bootstrap/ -> C -> cc, fixpoint
# verifies stage1==stage2==stage3 C emission and stage2==stage3 binaries.
# BOOT_BACKEND=c selects the legacy host-C stage1 build.
BOOT_CONFIG ?= release
BOOTDIR := build/$(BOOT_CONFIG)

stage0: ## Build and pin stage0 (host compiler from src/) under build/$(BOOT_CONFIG)/stage0
	$(MAKE) CONFIG=$(BOOT_CONFIG) all
	scripts/stage0-hash.sh verify
	mkdir -p "$(BOOTDIR)/stage0"
	cp "$(BOOTDIR)/aegir" "$(BOOTDIR)/stage0/aegir"
	cp "$(BOOTDIR)/librt.a" "$(BOOTDIR)/stage0/librt.a"

stage0-update-pin: ## Deliberately update the pinned stage0 source hash
	scripts/stage0-hash.sh update

stage1: stage0 ## Build bootstrap/ with stage0 into build/$(BOOT_CONFIG)/stage1/langc
	BOOT_CONFIG=$(BOOT_CONFIG) scripts/bootstrap-build.sh stage1

stage2: stage1 ## Build bootstrap/ with stage1 into build/$(BOOT_CONFIG)/stage2/langc
	BOOT_CONFIG=$(BOOT_CONFIG) scripts/bootstrap-build.sh stage2

fixpoint: stage2 ## Verify stage1==stage2==stage3 C and byte-identical stage2/stage3 binaries
	BOOT_CONFIG=$(BOOT_CONFIG) scripts/bootstrap-build.sh fixpoint

bootstrap: ## Run the complete stage0 -> stage1 -> stage2 -> fixpoint lane
	$(MAKE) BOOT_CONFIG=$(BOOT_CONFIG) stage0 stage1 stage2 fixpoint

selfhost-test: stage1 stage2 fixpoint ## Run self-hosted subset/stdlib/parity/determinism tests
	BOOT_CONFIG=$(BOOT_CONFIG) LANG_BIN="$(ROOT)/$(BOOTDIR)/aegir" tests/bootstrap/run_selfhost_tests.sh --cfg "$(BOOT_CONFIG)"

compat-test: $(BIN) ## Run compatibility corpus, deprecation/fix, and migration tests
	tests/compat/run_compat_tests.sh "$(BIN)"
	tests/tools/run_fix_tests.sh "$(BIN)"

fix-test: $(BIN) ## Run aegir fix + deprecation tests
	tests/tools/run_fix_tests.sh "$(BIN)"

agent-test: $(BIN) ## Run deterministic agent-ergonomics evaluation harness
	"$(PYTHON)" tests/agent/run_agent_tests.py "$(BIN)"

onboarding-test: ## Run the documented first-change walkthrough on a clean temp copy
	tests/onboarding/run_onboarding_test.sh

index: ## Build or update the prebuilt repository index for AI agents
	"$(PYTHON)" tools/index/build_index.py

index-check: ## Check that the prebuilt repository index is up to date
	"$(PYTHON)" tools/index/build_index.py --check

clean: ## Remove build artifacts for $(CONFIG)
	rm -rf "$(OBJDIR)"

distclean: ## Remove all build artifacts
	rm -rf build

help: ## Show this help text
	@awk 'BEGIN { FS = ":.*## " } /^[a-zA-Z0-9_-]+:.*## / { printf "  %-12s %s\n", $$1, $$2 }' Makefile

-include $(DEPS) $(UNIT_DEPS) $(FUZZ_DEPS) $(SECURITY_HARNESS_DEPS)
