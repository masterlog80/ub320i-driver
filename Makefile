.PHONY: setup probe firmware-plan install-rules install-service install-tools clean kernel kernel-clean install test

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

# Build and install the userspace tools (recorder and stream probe) so they
# survive reboots; /tmp is cleared at boot.
CC ?= cc
install-tools:
	install -d $(DESTDIR)/usr/local/bin
	$(CC) -O2 -Wall -Wextra -o $(DESTDIR)/usr/local/bin/ub320i_capture tools/ub320i_capture.c
	$(CC) -O2 -Wall -Wextra -o $(DESTDIR)/usr/local/bin/ub320i_dvr_probe tools/ub320i_dvr_probe.c

# Install the module, the DVB bring-up service, udev rules and modprobe options.
# Run with sudo. Put a 16-byte AP key at /etc/ub320i/ap-key.bin (or set
# UB320I_GENERATE_KEY=1 in /etc/default/ub320i) before plugging the tuner.
install-service:
	$(MAKE) -C kernel install
	$(MAKE) install-tools
	install -D -m 0755 scripts/ub320i-dvb-up $(DESTDIR)/usr/local/sbin/ub320i-dvb-up
	install -D -m 0755 scripts/provision_ap_key.sh $(DESTDIR)/usr/local/lib/ub320i/provision_ap_key.sh
	install -D -m 0644 systemd/ub320i-dvb.service $(DESTDIR)/etc/systemd/system/ub320i-dvb.service
	install -D -m 0644 driver/91-ub320i-dvb.rules $(DESTDIR)/etc/udev/rules.d/91-ub320i-dvb.rules
	install -D -m 0644 driver/ub320i.modprobe.conf $(DESTDIR)/etc/modprobe.d/ub320i.conf
	test -e $(DESTDIR)/etc/default/ub320i || install -D -m 0644 driver/ub320i.default $(DESTDIR)/etc/default/ub320i
	install -d -m 0700 $(DESTDIR)/etc/ub320i
	@if [ -z "$(DESTDIR)" ]; then systemctl daemon-reload && udevadm control --reload-rules; fi
	@echo "Installed. Plug the tuner; check: systemctl status ub320i-dvb"

clean:
	rm -f *.ts scan_results.txt
