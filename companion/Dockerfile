FROM python:3.12-slim-trixie

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    PYTHONPATH=/app

WORKDIR /app

# ffmpeg turns camera RTSP streams into MJPEG frames for the panel's live view;
# intel-media-va-driver enables Intel Quick Sync / VAAPI decode+scale when /dev/dri is passed through.
RUN apt-get update && apt-get install -y --no-install-recommends ffmpeg intel-media-va-driver && rm -rf /var/lib/apt/lists/*

COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt

COPY app ./app

# Docker deploy runs as this user (compose.yaml `user:`). The Home Assistant add-on runs as root, like other
# add-ons, so it can read /data/options.json and the passed-through /dev/dri render node.
RUN useradd --create-home --uid 10001 appuser && mkdir -p /data && chown -R appuser:appuser /app /data

EXPOSE 8088

HEALTHCHECK --interval=30s --timeout=5s --start-period=10s --retries=3 \
  CMD python -c "import urllib.request; urllib.request.urlopen('http://127.0.0.1:8088/healthz', timeout=3)" || exit 1

CMD ["uvicorn", "app.main:app", "--host", "0.0.0.0", "--port", "8088"]
