BLOOD ?= $(CURDIR)/.local/blood/blood
export BLOOD
VERSION := $(shell awk -F'"' '/^[[:space:]]*version:/ { print $$2 }' package.blood)
SOURCES = workspace.blood package.blood $(wildcard src/*.blood native/*.h) native/av.c native/smart.c native/codec.c

.PHONY: all test fixtures bench upstream setup bitrate
all: build/bloodflow

build/bloodflow: build/hflow build/bloodflow-session build/bloodflow.py
	cp $< $@

.PHONY: example revise-example
example: all .work/reordered.mp4
	@out=$$(mktemp -d .work/example.XXXXXXXX) && \
	    build/bloodflow smart .work/reordered.mp4 "$$out/clip.mp4" 500 4500 7500 11500 && \
	    echo "Saved $$out/clip.mp4"

revise-example: all .work/fixtures.stamp
	PYTHONPATH=python python3 examples/revise.py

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

build/hflow: build/libhflow.dylib native/cli.c native/codec_cli.h package.blood
	@test -n "$(VERSION)" || { echo "Missing package.blood version"; exit 1; }
	$(CC) -O3 -Wall -Wextra -DBLOODFLOW_VERSION='"$(VERSION)"' -Ibuild native/cli.c -Lbuild -lhflow -Wl,-rpath,@loader_path -o $@

fixtures: .work/long.mp4

.work/fixtures.stamp: scripts/fixtures.sh
	bash scripts/fixtures.sh
	touch $@

.work/long.mp4: .work/fixtures.stamp scripts/long.sh
	bash scripts/long.sh

build/codec-demo: $(SOURCES) examples/swap/package.blood examples/swap/src/codec.blood
	mkdir -p build
	$(BLOOD) build swap.codec.main --release -o $@

build/codec-c: examples/codec.c build/libhflow.dylib
	$(CC) -O2 -Wall -Wextra -Ibuild $< -Lbuild -lhflow -Wl,-rpath,@loader_path -o $@

build/demo: $(SOURCES) examples/swap/package.blood examples/swap/src/main.blood
	mkdir -p build
	$(BLOOD) build swap.main --release -o $@

build/decode: tests/decode.swift
	mkdir -p build
	swiftc -suppress-warnings $< -o $@

test: all build/demo build/codec-demo build/codec-c build/decode .work/fixtures.stamp .work/reordered.mp4
	$(BLOOD) lint
	$(BLOOD) test
	$(BLOOD) test --release
	$(BLOOD) test --seeds 512
	python3 tests/check.py
	python3 tests/smart.py
	python3 tests/workflows.py
	python3 tests/codecs.py

.PHONY: codec-test
codec-test: all build/codec-demo build/codec-c build/decode
	python3 tests/codecs.py

build/control: tests/control.c native/cli.c build/libhflow.dylib
	$(CC) -O3 -Wall -Wextra -DHF_CONTROL -Ibuild native/cli.c tests/control.c $$(pkg-config --cflags --libs libavformat libavcodec libavutil) -o $@

bench: all build/control build/decode fixtures
	mkdir -p results
	python3 tests/bench.py
	python3 scripts/report.py

.PHONY: charts check-charts
charts:
	python3 scripts/charts.py

check-charts:
	python3 scripts/charts.py --check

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

build/bloodflow-session: $(SOURCES) examples/swap/package.blood examples/swap/src/session.blood
	mkdir -p build
	$(BLOOD) build swap.session.main --release -o $@

build/bloodflow.py: python/bloodflow.py
	mkdir -p build
	install -m 755 $< $@

PREFIX ?= /usr/local
.PHONY: install
install: all
	install -d "$(DESTDIR)$(PREFIX)/libexec/bloodflow" "$(DESTDIR)$(PREFIX)/bin" "$(DESTDIR)$(PREFIX)/include" "$(DESTDIR)$(PREFIX)/lib"
	install -m 755 build/bloodflow build/bloodflow-session build/bloodflow.py build/libhflow.dylib "$(DESTDIR)$(PREFIX)/libexec/bloodflow/"
	install -m 644 build/hflow.h "$(DESTDIR)$(PREFIX)/include/"
	@test "$$(readlink "$(DESTDIR)$(PREFIX)/lib/libhflow.dylib")" = ../libexec/bloodflow/libhflow.dylib || \
	    ln -s ../libexec/bloodflow/libhflow.dylib "$(DESTDIR)$(PREFIX)/lib/libhflow.dylib"
	@test "$$(readlink "$(DESTDIR)$(PREFIX)/bin/bloodflow")" = ../libexec/bloodflow/bloodflow || \
	    ln -s ../libexec/bloodflow/bloodflow "$(DESTDIR)$(PREFIX)/bin/bloodflow"

.work/hour.mp4: scripts/hour.sh
	bash scripts/hour.sh

.work/batch.mp4: .work/fixtures.stamp scripts/long.sh
	bash scripts/long.sh 320 batch.mp4

.PHONY: workflows-bench
workflows-bench: all build/decode .work/fixtures.stamp .work/hour.mp4 .work/batch.mp4
	python3 tests/workflows_bench.py

.work/uhd.mp4: scripts/uhd.sh
	bash scripts/uhd.sh

.PHONY: uhd-bench
uhd-bench: all build/decode .work/uhd.mp4
	python3 tests/smart_bench.py --uhd

.PHONY: node-test
node-test: all .work/fixtures.stamp
	node tests/node.mjs

.PHONY: corpus
corpus: all
	@test -n "$(MEDIA_DIR)" || { echo "Set MEDIA_DIR to a local media directory"; exit 2; }
	python3 tests/corpus.py "$(MEDIA_DIR)"
