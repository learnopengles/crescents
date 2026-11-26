"""Writes the page from platforms/web/shell.html to stdout.

Fills in the file sizes for the loading bar. Without --debug it also leaves
out each debug block: from a /* debug */ to the next /* /debug */ comment,
or from <!-- debug --> to the next <!-- /debug -->.

    python3 tools/shell_page.py [--debug] shell.html index.wasm texture...
"""
import re
import sys
from pathlib import Path

BLOCKS = [re.compile(r"/\* debug \*/.*?/\* /debug \*/", re.S),
          re.compile(r"<!-- debug -->.*?<!-- /debug -->", re.S)]
MARKERS = re.compile(r"/\* /?debug \*/|<!-- /?debug -->")


def main():
    args = sys.argv[1:]
    debug = bool(args) and args[0] == "--debug"
    if debug:
        args = args[1:]
    shell, *sized = args
    page = Path(shell).read_text()
    page = page.replace("[/* file sizes */]", str([Path(p).stat().st_size for p in sized]))
    if not debug:
        for block in BLOCKS:
            page = block.sub("", page)
        stray = MARKERS.search(page)
        if stray:
            sys.exit(f"{shell}: unmatched {stray.group(0)}")
    sys.stdout.write(page)


if __name__ == "__main__":
    main()
