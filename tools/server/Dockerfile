# Built from tools/ (see compose.yml), so that ttr.py is taken from tools/recordings and never copied in the repo.
FROM python:3.13-slim
ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
RUN groupadd -g 10001 app && useradd -u 10001 -g app -M -d /nonexistent -s /usr/sbin/nologin app && install -d -o app -g app -m 700 /data
COPY recordings/ttr.py /app/recordings/
COPY server/api.py server/store.py server/admin.py /app/server/
WORKDIR /app/server
USER 10001:10001
EXPOSE 8080
HEALTHCHECK --interval=60s --timeout=8s --start-period=10s CMD ["python", "-c", "import urllib.request as u; u.urlopen('http://127.0.0.1:8080/health', timeout=6)"]
CMD ["python", "api.py"]
