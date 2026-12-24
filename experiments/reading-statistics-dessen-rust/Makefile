# Standalone Rust Dessen application (never compiles firmware).
DESSEN := ../../dessen
RISCV ?= $(HOME)/.platformio/tools/toolchain-riscv32-esp/bin/riscv32-esp-elf-
# Experimental native overlay guest; hardware memory validation required.
# Keep the 1 KiB stack guard.
APP_VARIANT ?= full
APP_MEM ?= $(if $(filter universal,$(APP_VARIANT)),103424,458752)
VARIANT_FLAGS := $(if $(filter universal,$(APP_VARIANT)),--cfg universal,)
.PHONY: all test test-clean
all: build/app.bin
build/dessen_compact.rs: compact_sdk.py $(DESSEN)/sdk/dessen.rs
	mkdir -p build
	python3 compact_sdk.py $(DESSEN)/sdk/dessen.rs $@
build/memory-$(APP_VARIANT)-$(APP_MEM):
	mkdir -p build
	rm -f build/memory-*
	touch $@
build/app.bin: build/memory-$(APP_VARIANT)-$(APP_MEM) Makefile save_restore.S build/dessen_compact.rs readstats.rs metalio_fonts.rs wide_math.rs dashboard.rs preview.rs bookhero.rs cached_cover.rs pages.rs calendar.rs sync.rs qr.rs server.rs server_books.rs crosspoint_sync.rs session_history.rs session_history_universal.rs book_cache.rs history_checkpoint.rs native_history.rs history_upload.rs settings.rs sleep.rs overlay.rs overlay_png.rs book_filters.rs $(DESSEN)/sdk/dessen.rs $(DESSEN)/sdk/crt0.S $(DESSEN)/sdk/rt.c $(DESSEN)/sdk/app.ld
	mkdir -p build
	RUSTC_BOOTSTRAP=1 rustc $(VARIANT_FLAGS) -Z location-detail=none -C target-feature=+relax,+save-restore -C llvm-args=-enable-machine-outliner=always --target riscv32im-unknown-none-elf --crate-type staticlib -C panic=abort -C opt-level=z -C codegen-units=1 -C lto=fat -C embed-bitcode=yes -o build/libreadstats.a readstats.rs
	$(RISCV)gcc -march=rv32im -mabi=ilp32 -nostdlib -Os -ffreestanding -fno-tree-loop-distribute-patterns -mrelax -ffunction-sections -T $(DESSEN)/sdk/app.ld -Wl,--defsym,APP_MEM=$(APP_MEM) $(DESSEN)/sdk/crt0.S $(DESSEN)/sdk/rt.c save_restore.S build/libreadstats.a -o build/app.elf -Wl,--gc-sections,--no-warn-rwx-segments,--no-relax-gp
	$(RISCV)objcopy -O binary build/app.elf $@
# Paint the unused guest region and enforce a 1 KiB minimum written-stack margin.
# Derive the boundary from the linked ELF, not a hardcoded binary size.
test: all
	rustc --edition=2021 --test test_wide_math.rs -o build/test_wide_math
	build/test_wide_math
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_fixture.py $(DESSEN)/build/dessen build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_sync.py $(DESSEN)/build/dessen build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_eego_layout.py $(DESSEN) build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_sleep_recovery.py $(DESSEN)/build/dessen build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_unpair.py $(DESSEN)/build/dessen build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_session_history.py $(DESSEN)/build/dessen build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_sync_state.py $(DESSEN)/build/dessen build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_history_upload.py $(DESSEN)/build/dessen build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_calendar_books.py $(DESSEN) build/app.bin
	DESSEN_TEST_STACK_START=$$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}') python3 test_crosspoint_sync.py $(DESSEN)/build/dessen build/app.bin

# Run the original upstream host against the same guest, with no Razor-Crest ABI extensions.
CLEAN_DESSEN_HOST ?= ../../../crosspoint-dessen-clean/dessen/build/dessen
test-clean: all
	DESSEN_PAINT="0 0 $$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}')" python3 test_clean_dessen.py "$(CLEAN_DESSEN_HOST)" build/app.bin
ifneq ($(APP_VARIANT),universal)
	rustc --edition=2021 -O test_overlay_png.rs -o build/test_overlay_png
	DESSEN_PAINT="0 0 $$($(RISCV)size -A build/app.elf | awk '$$1 == ".bss" {print $$2+$$3}')" python3 test_overlay.py "$(CLEAN_DESSEN_HOST)" build/app.bin build/test_overlay_png
endif
