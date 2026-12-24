# Windows USBPcap capture guide for the KWorld UB320-i

## Goal

Capture one complete successful session with the original KWorld driver and TV application:

1. Cold USB enumeration and firmware upload.
2. Warm-device enumeration.
3. Operational initialization.
4. Tune to one known-good channel.
5. Sustained TV preview for 20–30 seconds.
6. Preview stop and application shutdown.

The capture is intended to establish actual USB setup packets, I²C transactions, reset sequencing, tuner programming, PID/pipe behavior and bulk endpoint traffic.

## Preparation

1. Install Wireshark for Windows and ensure USBPcap is selected in the installer.
2. Reboot if requested.
3. Confirm the KWorld driver and TV application work before collecting the trace.
4. Identify one channel that reliably displays video.
5. Close the KWorld application and unplug the tuner.

## Capture

1. Run Wireshark as Administrator.
2. Open Capture Options.
3. Select the USBPcap interface for the root hub where the tuner will be attached. If uncertain, capture all USBPcap interfaces; the file will be larger but avoids missing the device.
4. Start capture before connecting the UB320-i.
5. Plug in the tuner.
6. Wait for the cold device (`1738:5211`) to load firmware and re-enumerate as the warm device (`1b80:b320`).
7. Wait about 10 seconds.
8. Open the official KWorld TV application.
9. Manually select a known-good channel.
10. Start TV preview and leave it running for 20–30 seconds.
11. Stop preview, close the application, then stop Wireshark.
12. Save the unfiltered capture as `ub320i-full-session.pcapng`.

Do not filter the capture before saving, and keep the original private: a root-hub capture also records the keyboard, mouse and other devices on that bus. Before committing or sharing it, filter it to the tuner's USB addresses:

```sh
python3 scripts/ub320i_strip_capture.py raw.pcapng ub320i-full-session.pcapng 7 8
```

## Event log

Write down approximate local timestamps for:

- Capture started.
- Tuner plugged in.
- Cold ID first appeared.
- Warm ID first appeared.
- KWorld application opened.
- Channel selected.
- Preview started.
- Preview stopped.
- Application closed.
- Capture stopped.

Also provide the Windows version, KWorld driver version, TV application version, selected channel/frequency and confirmation that video was actually displayed.

## Useful Wireshark display filters

These are for analyzing the saved capture, not for limiting the original capture:

- USB device traffic: `usb.device_address == N`
- Endpoint 0x81: `usb.endpoint_address == 0x81`
- Endpoint 0x82: `usb.endpoint_address == 0x82`

Use Wireshark's filter autocomplete for fields available in your installed version. Identify control versus bulk traffic from the packet-details pane and endpoint descriptors rather than relying on numeric transfer-type values copied from another Wireshark version. Expand the USB setup section to inspect `bmRequestType`, `bRequest`, `wValue`, `wIndex` and `wLength`.

## Privacy and size

USBPcap captures traffic from other devices on the selected root hub too. Disconnect unrelated devices where practical, avoid entering passwords or other sensitive data during the capture, and share the complete file only through a suitable private channel if it contains unrelated USB activity.
