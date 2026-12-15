"""Shared response helpers for browser views on the LAN photo receiver."""

from os import fstat
from pathlib import Path
from shutil import copyfileobj


STUDIO_PREFIX = "/studio-assets/"
STUDIO_DIR = Path(__file__).resolve().parent / "host" / "studio"
STUDIO_ASSETS = {
    "studio.css": "text/css; charset=utf-8",
    "icons.svg": "image/svg+xml",
    "world-garden.webp": "image/webp",
    "bead-sample.webp": "image/webp",
    "bead-sample.png": "image/png",
}


def serve_studio_asset(request):
    if not request.path.startswith(STUDIO_PREFIX):
        return False
    name = request.path.removeprefix(STUDIO_PREFIX)
    if not is_local_browser(request):
        request.send_error(403)
    elif name in STUDIO_ASSETS:
        send_file(request, STUDIO_DIR / name, STUDIO_ASSETS[name])
    else:
        request.send_error(404)
    return True


def is_local_browser(request):
    # The receiver listens on the LAN, so check both source and Host.
    port = request.server.server_port
    return (request.client_address[0] == "127.0.0.1"
            and request.headers.get_all("Host") in ([f"127.0.0.1:{port}"], [f"localhost:{port}"]))


def send_content(request, content_type, body, size):
    request.send_response(200)
    request.send_header("Content-Type", content_type)
    request.send_header("Content-Length", str(size))
    request.send_header("Cache-Control", "no-store")
    request.send_header("X-Content-Type-Options", "nosniff")
    request.send_header("Cross-Origin-Resource-Policy", "same-origin")
    request.send_header("Content-Security-Policy",
                        "default-src 'none'; script-src 'self'; style-src 'self'; "
                        "img-src 'self' blob:; connect-src 'self'; worker-src 'self'; "
                        "base-uri 'none'; form-action 'none'; frame-ancestors 'none'")
    request.end_headers()
    try:
        copyfileobj(body, request.wfile)
    except (BrokenPipeError, ConnectionResetError):
        pass


def send_file(request, path, content_type):
    try:
        body = path.open("rb")
    except OSError:
        request.send_error(404)
        return
    with body:
        send_content(request, content_type, body, fstat(body.fileno()).st_size)
