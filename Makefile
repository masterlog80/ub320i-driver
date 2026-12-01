.PHONY: setup probe firmware-plan install-rules clean kernel kernel-clean install test

FW_FILE := firmware/ub320i.fw

setup:
	@echo "Install PyUSB: python3 -m pip install pyusb"
	@echo "Inspect USB descriptors: make probe"
	@echo "Preview firmware plan: make firmware-plan"
	@echo "No tuner, scan, or stream command is currently implemented."
	@echo "The previous operational prototypes are archived under research/legacy/."

probe:
	python3 ub320i_probe.py

firmware-plan:
	python3 load_firmware.py $(FW_FILE) --dry-run

kernel:
	$(MAKE) -C kernel

kernel-clean:
	$(MAKE) -C kernel clean

# Install the out-of-tree kernel module and firmware. Run with sudo.
install:
	$(MAKE) -C kernel install

test:
	$(MAKE) -C tests clean test

install-rules:
	sudo install -D -m 0644 driver/90-ub320i.rules /etc/udev/rules.d/90-ub320i.rules
	sudo udevadm control --reload-rules
	sudo udevadm trigger
	@echo "USB permissions installed. Replug the tuner."

clean:
	rm -f *.ts scan_results.txt
