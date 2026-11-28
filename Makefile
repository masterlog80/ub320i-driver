.PHONY: setup probe firmware-plan install-rules clean

FW_FILE := firmware/ub320i.fw
UDEV_RULE := rules/99-ub320i.rules

setup:
	@echo "Install PyUSB: python3 -m pip install pyusb"
	@echo "Optional USB permissions: make install-rules"
	@echo "Inspect descriptors: make probe"
	@echo "Preview firmware transfer only: make firmware-plan"
	@echo "No tuner, scan, or stream command is currently implemented."

probe:
	python3 ub320i_probe.py

firmware-plan:
	python3 load_firmware.py $(FW_FILE) --dry-run

install-rules:
	sudo install -D -m 0644 $(UDEV_RULE) /etc/udev/rules.d/99-ub320i.rules
	sudo udevadm control --reload-rules
	sudo udevadm trigger
	@echo "USB permissions installed. Replug the tuner."

clean:
	rm -f *.ts scan_results.txt
