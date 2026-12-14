LOCAL_ZIG := ../../work/c-eval/compiler/ziglang/zig
ZIG ?= $(if $(wildcard $(LOCAL_ZIG)),$(LOCAL_ZIG),zig)
export ZIG_GLOBAL_CACHE_DIR ?= $(CURDIR)/build/zig-global
export ZIG_LOCAL_CACHE_DIR ?= $(CURDIR)/build/zig-local
CFLAGS := -target aarch64-linux-musl -mcpu=cortex_a53 -std=c11 -Oz -Wall -Wextra -Werror -pthread -static -s

.PHONY: all build-agent build-probe-test check dashboard check-live
all: build-agent check
build-agent:
	mkdir -p build
	"$(ZIG)" cc $(CFLAGS) agent.c network_probe.c second_sample.c -o build/ax18-metrics
	file build/ax18-metrics
	shasum -a 256 build/ax18-metrics

build-probe-test:
	mkdir -p build
	"$(ZIG)" cc $(CFLAGS) -UNDEBUG test-network-probe.c second_sample.c -o build/test-network-probe

check:
	node --check receiver.cjs
	node --check second-store.cjs
	node test-receiver.cjs
	node -e 'const body=require("node:fs").readFileSync("docs/example.prom","utf8"); require("node:assert/strict").equal(require("./receiver.cjs").validate(body),body)'
	sh -n ax18-metrics.init
	plutil -lint local.ax18.metrics.plist
	mkdir -p build
	cd build && python3 ../dashboard.py
	cmp ax18-router.json build/ax18-router.json

dashboard:
	python3 dashboard.py

check-live:
	python3 verify.py live
	python3 sample_stats.py
