# Userspace UB320-i stream server. Build from the repository root:
#   docker build -f userspace/Dockerfile -t ub320i-stream .
# Run (the tuner needs USB access; a bound kernel driver must not hold it):
#   docker run --rm --privileged -v /dev/bus/usb:/dev/bus/usb -p 8080:8080 ub320i-stream --channel 24
FROM python:3.12-slim

RUN apt-get update \
 && apt-get install -y --no-install-recommends libusb-1.0-0 \
 && rm -rf /var/lib/apt/lists/* \
 && pip install --no-cache-dir pyusb

WORKDIR /app
COPY userspace/ /app/userspace/
COPY load_firmware.py /app/load_firmware.py
COPY firmware/ub320i.fw /app/firmware/ub320i.fw

EXPOSE 8080
HEALTHCHECK --interval=15s --timeout=5s --start-period=60s --retries=3 \
  CMD python3 -c "import urllib.request,sys; sys.exit(0 if urllib.request.urlopen('http://127.0.0.1:8080/healthz', timeout=3).status == 200 else 1)"

# Serves http://<host>:8080/stream.ts, /status.json and /healthz; no file output.
ENTRYPOINT ["python3", "/app/userspace/ub320i_stream.py", "--http-port", "8080", "--out", "none"]
CMD ["--channel", "24"]
