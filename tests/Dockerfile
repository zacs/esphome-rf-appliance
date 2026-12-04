# Image for tests/hw_smoke.py: the RF puck's hardware smoke test and soak monitor, without touching the host's Python.
#
# Build straight from GitHub (no clone needed):
#   docker build -t rf-puck-smoke "https://github.com/zacs/esphome-rf-appliance.git#claude/sweet-fermi-j42fd2:tests"
# Run:
#   docker run --rm --env-file rf-puck.env rf-puck-smoke <device-ip>
# See docs/M5-BRINGUP.md, steps 3 and 5.

# Python 3.13.18, slim Debian bookworm. Multi-arch (amd64, arm64, ...), pinned by digest.
FROM python:3.13.18-slim-bookworm@sha256:f0fa218d5b06f9b9235024fa061cde2cb141f726de52134471053d2d9b5324a3

# Unbuffered, so `docker logs` shows progress as it happens
ENV PYTHONUNBUFFERED=1 \
    PYTHONDONTWRITEBYTECODE=1 \
    PIP_NO_CACHE_DIR=1 \
    PIP_DISABLE_PIP_VERSION_CHECK=1

# The one dependency, at the version Home Assistant pins
RUN pip install aioesphomeapi==46.30.0

COPY hw_smoke.py /app/hw_smoke.py

# It only opens a TCP connection to the puck: no root. Run with --user "$(id -u):$(id -g)" and a volume on /data
# to keep a CSV owned by you.
WORKDIR /data
USER nobody
ENTRYPOINT ["python", "/app/hw_smoke.py"]
