"""Set the share addresses in the linked HTML written to standard output."""
import html
import ipaddress
import os
import re
import sys
from urllib.parse import urlsplit


def share_base(site):
    if not site:
        return ""
    try:
        # urlsplit is a parser. Reject characters it silently strips and
        # backslashes, which browsers can interpret as path separators.
        if any(c.isspace() or c in '\\?#' or ord(c) < 32 or ord(c) == 127 for c in site):
            raise ValueError
        url = urlsplit(site)
        host = (url.hostname or "").rstrip(".")
        port = url.port
        if url.scheme != "https" or url.username is not None or not host or port == 0:
            raise ValueError
        try:
            public = ipaddress.ip_address(host).is_global
        except ValueError:
            public = "." in host and host.rsplit(".", 1)[1][:1].isalpha() and all(
                re.fullmatch(r"[a-z0-9](?:[a-z0-9-]*[a-z0-9])?", label) for label in host.split(".")
            ) and not host.endswith((".localhost", ".local", ".test", ".invalid", ".example"))
        if not public:
            raise ValueError
    except ValueError:
        sys.exit("dist: SITE_URL must be the public HTTPS address of the page's folder")
    return html.escape(site.rstrip("/") + "/", quote=True)


page = sys.stdin.read()
site = share_base(os.environ.get("SITE_URL", ""))
if site:
    page = page.replace("</title>", '</title><meta property="og:url" content="' + site + '">', 1)

# The HTML minifier may omit the quotes around the relative filename.
page, count = re.subn(r'\bcontent=(?:"poster\.jpg"|poster\.jpg)(?=[\s>])',
                      lambda _: 'content="' + site + 'poster.jpg"', page)
if count != 2:
    sys.exit("dist: expected two poster.jpg share images in the linked page")
sys.stdout.write(page)
