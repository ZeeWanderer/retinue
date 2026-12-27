DOCS_BASE ?= /retinue/
export DOCS_BASE

VERSION := $(strip $(shell cat VERSION))
PLATFORM := $(shell uname -s | tr '[:upper:]' '[:lower:]')-$(shell uname -m)
PRESET ?= release
PREVIEW_MEDIA ?= all
PREVIEW_SCALE ?= 1
PREVIEW_LAYOUT ?= comparison
PREVIEW_SETS ?= companion reference
PREVIEW_SCENES ?= all
PREVIEW_RESOLUTIONS ?= 1920x1080 2560x1440

.DEFAULT_GOAL := all
.PHONY: format format-check tidy
format format-check:
	python3 scripts/cxx.py $@ $(FILES)

tidy:
	python3 scripts/cxx.py tidy --preset $(PRESET) $(TIDY_ARGS) $(FILES)

.PHONY: all build dev prod service test-service test-service-systemd \
	previews previews-all previews-wf previews-poe2 previews-gui ui-reference-setup fix-executables \
	test test-product test-clients test-unit test-wayland test-input test-tools test-release \
	test-staging test-build check package clean bench-compare bump-version

# Build each release tree with a single writer. Ninja still schedules compilation.
.NOTPARALLEL: build dev prod test check

all: build
build: dev prod
dev: dev-clients
prod: prod-clients

components := clients poe2companion wfcompanion wfgui arccompanion inspect service
stages := $(addprefix dev-,$(components)) $(addprefix prod-,$(components))
.PHONY: $(stages)
$(stages): mode = $(firstword $(subst -, ,$@))
$(stages): component = $(lastword $(subst -, ,$@))
$(stages): preset = $(if $(filter prod,$(mode)),release,debug)
$(stages):
	./scripts/build-clients $(preset) $(component) $(if $(filter clients,$(component)),service)
	./scripts/stage-clients $(mode) $(component)

preview_clients := $(if $(strip $(PREVIEW_BIN_DIR)),,$(filter companion,$(PREVIEW_SETS)))
previews: previews-all
.NOTPARALLEL: previews-all
previews-all: $(if $(preview_clients),dev-wfcompanion dev-poe2companion)
previews-wf: $(if $(preview_clients),dev-wfcompanion)
previews-poe2: $(if $(preview_clients),dev-poe2companion)
previews-all previews-wf previews-poe2: game = $(subst wf,warframe,$(patsubst previews-%,%,$@))
previews-all previews-wf previews-poe2:
	PREVIEW_SCALE='$(PREVIEW_SCALE)' \
	PREVIEW_LAYOUT='$(PREVIEW_LAYOUT)' \
	PREVIEW_MEDIA='$(PREVIEW_MEDIA)' \
	PREVIEW_SETS='$(PREVIEW_SETS)' \
	PREVIEW_SCENES='$(PREVIEW_SCENES)' \
	PREVIEW_RESOLUTIONS='$(PREVIEW_RESOLUTIONS)' \
	./scripts/generate-previews $(game)

previews-gui: $(if $(strip $(PREVIEW_BIN_DIR)),,dev-wfgui)
	PREVIEW_SETS='$(PREVIEW_SETS)' node tools/ui-reference/gui-previews.mjs

ui-reference-setup:
	./scripts/setup-ui-reference

fix-executables:
	bash ./scripts/fix-executables

test: test-product test-build test-staging test-tools

service:
	./scripts/build-clients $(PRESET) service

test-service: service
	ctest --preset $(PRESET) -L service $(CTEST_ARGS)

test-service-systemd:
	./scripts/build-clients $(PRESET) test-service-systemd

test-product test-clients:
	./scripts/build-clients $(PRESET) clients service retinue-tests
	ctest --preset $(PRESET) $(if $(filter test-clients,$@),-LE service) --no-tests=error $(CTEST_ARGS)

test-unit:
	$(if $(strip $(AREA)),,$(error specify AREA, e.g. make test-unit AREA=poe2companion))
	./scripts/build-clients $(PRESET) "unit-$(AREA)"
	ctest --preset $(PRESET) -R '^$(AREA)$$' --no-tests=error $(CTEST_ARGS)

test-wayland:
	./scripts/build-clients $(PRESET) wayland-check
	bash scripts/tests/wayland.sh "_build/cxx/$(PRESET)/test/wayland-check"

test-input:
	./scripts/build-clients $(PRESET) interaction-check game-input-check warframe-host-check wfcompanion
	xvfb-run -a timeout 8s "_build/cxx/$(PRESET)/test/game-input-check"
	bash scripts/tests/input.sh "_build/cxx/$(PRESET)/test/interaction-check"
	/usr/bin/python3 -B scripts/tests/desktop.py "_build/cxx/$(PRESET)/test/warframe-host-check"
	/usr/bin/python3 -B test/wfcompanion/capture.py "_build/cxx/$(PRESET)/bin/wfcompanion"

test-tools:
	python3 -m unittest discover -s tools/benchmarks
	python3 -m unittest discover -s tools/profiling
	python3 -m unittest discover -s scripts/tests -p 'test_*.py'

bench-compare:
	@test -n "$(BENCH_BEFORE)" -a -n "$(BENCH_AFTER)" -a -n "$(BENCH_POLICY)" || { printf '%s\n' 'Set BENCH_BEFORE, BENCH_AFTER and BENCH_POLICY'; exit 2; }
	python3 tools/benchmarks/compare.py "$(BENCH_BEFORE)" "$(BENCH_AFTER)" --policy "$(BENCH_POLICY)"

test-staging:
	./scripts/test-quiet staging

test-build:
	./scripts/test-quiet build

test-release:
	./scripts/build-clients release clients service
	./scripts/test-quiet release

bump-version:
	python3 scripts/bump-version.py "$(NEW_VERSION)"

check: format-check test test-release

package:
	./scripts/build-clients release clients service
	./scripts/stage-clients prod package "retinue-$(VERSION)-$(PLATFORM)"

clean:
	rm -rf _build dev prod

.PHONY: docs docs-setup docs-site docs-check docs-serve test-docs
docs-setup: tools/docs/node_modules/.package-lock.json

tools/docs/node_modules/.package-lock.json: tools/docs/package.json tools/docs/package-lock.json
	npm ci --prefix tools/docs --no-audit --no-fund

docs-site:
	npm --prefix tools/docs run build

docs: docs-setup
	+$(MAKE) docs-site

docs-check:
	node tools/docs/check.mjs

docs-serve:
	npm --prefix tools/docs run preview -- --port 4321

test-docs: docs-setup
	npm --prefix tools/docs test
