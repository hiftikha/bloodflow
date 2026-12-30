BLOOD ?= $(CURDIR)/.local/blood/blood
export BLOOD
SOURCES = workspace.blood package.blood $(wildcard src/*.blood native/*.h) native/av.c native/smart.c

.PHONY: all test fixtures bench upstream setup bitrate
all: build/bloodflow

build/bloodflow: build/hflow
	cp $< $@

.PHONY: example
example: all .work/reordered.mp4
	@out=$$(mktemp -d .work/example.XXXXXXXX) && \
	    build/bloodflow smart .work/reordered.mp4 "$$out/clip.mp4" 500 4500 7500 11500 && \
	    echo "Saved $$out/clip.mp4"

setup:
	bash scripts/setup.sh

upstream:
	bash scripts/upstream.sh

bitrate:
	mkdir -p .work results
	bash scripts/bitrate.sh > results/bitrate.csv

build/libhflow.dylib: $(SOURCES)
	mkdir -p build
	$(BLOOD) build hflow --release --emit cdylib --emit-header build/hflow.h -o $@

build/hflow: build/libhflow.dylib native/cli.c
	$(CC) -O3 -Wall -Wextra -Ibuild native/cli.c -Lbuild -lhflow -Wl,-rpath,@loader_path -o $@

fixtures: .work/long.mp4

.work/fixtures.stamp: scripts/fixtures.sh
	bash scripts/fixtures.sh
	touch $@

.work/long.mp4: .work/fixtures.stamp scripts/long.sh
	bash scripts/long.sh

build/demo: $(SOURCES) examples/swap/package.blood examples/swap/src/main.blood
	mkdir -p build
	$(BLOOD) build swap.main --release -o $@

build/decode: tests/decode.swift
	mkdir -p build
	swiftc -suppress-warnings $< -o $@

test: all build/demo build/decode .work/fixtures.stamp .work/reordered.mp4
	$(BLOOD) lint
	$(BLOOD) test
	$(BLOOD) test --release
	$(BLOOD) test --seeds 512
	python3 tests/check.py
	python3 tests/smart.py

build/control: tests/control.c native/cli.c build/libhflow.dylib
	$(CC) -O3 -Wall -Wextra -Ibuild native/cli.c tests/control.c $$(pkg-config --cflags --libs libavformat libavcodec libavutil) -o $@

bench: all build/control build/decode fixtures
	mkdir -p results
	python3 tests/bench.py
	python3 scripts/report.py

.work/reordered.mp4: scripts/reordered.sh
	bash scripts/reordered.sh

.PHONY: smart-test smart-bench
smart-test: all build/decode .work/reordered.mp4
	python3 tests/smart.py

smart-bench: all build/decode .work/reordered.mp4 .work/fixtures.stamp
	mkdir -p results
	python3 tests/smart_bench.py
	python3 scripts/smart_report.py

.PHONY: smart-stress
smart-stress: all build/decode .work/reordered.mp4 .work/fixtures.stamp
	mkdir -p results
	python3 tests/smart_stress.py

build/split: $(SOURCES) examples/swap/package.blood examples/swap/src/split.blood
	mkdir -p build
	$(BLOOD) build swap.split.main --release -o $@

.PHONY: split-bench
split-bench: all build/split build/decode fixtures
	python3 tests/split_bench.py
