.PHONY: setup probe firmware-plan install-rules install-service install-service-files install-kernel uninstall-service uninstall-service-files install-userspace uninstall-userspace install-tools clean kernel kernel-clean install test

FW_FILE := firmware/ub320i.fw

setup:
	@echo "See README.md. Kernel driver: sudo make install-service"
	@echo "Userspace driver: sudo python3 userspace/ub320i_daemon.py"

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
# Run with sudo. A random 16-byte AP key is generated on first use (see
# /etc/default/ub320i); put your own at /etc/ub320i/ap-key.bin to override.
install-service: install-kernel install-service-files

install-kernel:
	$(MAKE) -C kernel install

# Everything except the kernel module (also what the staged-install test runs).
install-service-files: install-tools
	install -D -m 0755 scripts/ub320i-dvb-up $(DESTDIR)/usr/local/sbin/ub320i-dvb-up
	install -D -m 0755 scripts/provision_ap_key.sh $(DESTDIR)/usr/local/lib/ub320i/provision_ap_key.sh
	install -D -m 0644 systemd/ub320i-dvb.service $(DESTDIR)/etc/systemd/system/ub320i-dvb.service
	install -D -m 0644 driver/91-ub320i-dvb.rules $(DESTDIR)/etc/udev/rules.d/91-ub320i-dvb.rules
	install -D -m 0644 driver/ub320i.modprobe.conf $(DESTDIR)/etc/modprobe.d/ub320i.conf
	test -e $(DESTDIR)/etc/default/ub320i || install -D -m 0644 driver/ub320i.default $(DESTDIR)/etc/default/ub320i
	install -d -m 0700 $(DESTDIR)/etc/ub320i
	@if [ -z "$(DESTDIR)" ]; then systemctl daemon-reload && udevadm control --reload-rules; fi
	@echo "Installed. Plug the tuner; check: systemctl status ub320i-dvb"

# Remove what install-service installed. Your settings (/etc/default/ub320i) and the
# generated key (/etc/ub320i) are kept; delete them by hand if you want them gone.
uninstall-service:
	@if [ -z "$(DESTDIR)" ]; then systemctl stop ub320i-dvb 2>/dev/null || true; rmmod ub320i_fw 2>/dev/null || true; fi
	$(MAKE) uninstall-service-files
	$(MAKE) -C kernel uninstall

uninstall-service-files:
	rm -f $(DESTDIR)/usr/local/bin/ub320i_capture $(DESTDIR)/usr/local/bin/ub320i_dvr_probe
	rm -f $(DESTDIR)/usr/local/sbin/ub320i-dvb-up
	rm -f $(DESTDIR)/usr/local/lib/ub320i/provision_ap_key.sh
	-rmdir $(DESTDIR)/usr/local/lib/ub320i 2>/dev/null
	rm -f $(DESTDIR)/etc/systemd/system/ub320i-dvb.service
	rm -f $(DESTDIR)/etc/udev/rules.d/91-ub320i-dvb.rules
	rm -f $(DESTDIR)/etc/modprobe.d/ub320i.conf
	@if [ -z "$(DESTDIR)" ]; then systemctl daemon-reload; udevadm control --reload-rules; fi
	@echo "Removed. Kept /etc/default/ub320i and /etc/ub320i (settings and key)."

# Userspace driver as a systemd service (no kernel module, no Docker). Run with sudo, then:
#   sudo systemctl enable --now ub320i-tuner
install-userspace:
	install -d $(DESTDIR)/opt/ub320i/userspace/ub320i $(DESTDIR)/opt/ub320i/firmware
	install -m 0644 userspace/ub320i/*.py $(DESTDIR)/opt/ub320i/userspace/ub320i/
	install -m 0755 userspace/ub320i_daemon.py $(DESTDIR)/opt/ub320i/userspace/ub320i_daemon.py
	install -m 0644 load_firmware.py $(DESTDIR)/opt/ub320i/load_firmware.py
	install -m 0644 firmware/ub320i.fw $(DESTDIR)/opt/ub320i/firmware/ub320i.fw
	install -D -m 0644 systemd/ub320i-tuner.service $(DESTDIR)/etc/systemd/system/ub320i-tuner.service
	test -e $(DESTDIR)/etc/default/ub320i-tuner || install -D -m 0644 driver/ub320i-tuner.default $(DESTDIR)/etc/default/ub320i-tuner
	@if [ -z "$(DESTDIR)" ]; then systemctl daemon-reload; fi
	@echo "Installed. Start it with: sudo systemctl enable --now ub320i-tuner"

# Keeps /etc/default/ub320i-tuner (your settings).
uninstall-userspace:
	@if [ -z "$(DESTDIR)" ]; then systemctl disable --now ub320i-tuner 2>/dev/null || true; fi
	rm -rf $(DESTDIR)/opt/ub320i
	rm -f $(DESTDIR)/etc/systemd/system/ub320i-tuner.service
	@if [ -z "$(DESTDIR)" ]; then systemctl daemon-reload; fi
	@echo "Removed. Kept /etc/default/ub320i-tuner."

clean:
	rm -f *.ts scan_results.txt
