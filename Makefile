# Repository tooling; documentation builds remain in docs/Makefile.
# Python packages (CLI, DataViewer, UltraZohm library) use ./uz_developer.
CEEDLING ?= ceedling

.PHONY: help ceedling-test ceedling-test-with-export

help:
	@echo "make ceedling-test             Run C tests (no documentation setup required)"
	@echo "make ceedling-test-with-export Run all C tests with PMSM CSV export enabled"
	@echo "./uz_developer uzlib --help    UltraZohm library and PMSM catalog tasks"

ceedling-test:
	cd vitis/software/Baremetal && $(CEEDLING) test:all

ceedling-test-with-export:
	cd vitis/software/Baremetal && $(CEEDLING) --mixin=config/csv_export.yml test:all
