#!/usr/bin/env python

import re
import socketserver
import time

from http.server import SimpleHTTPRequestHandler

PORT = 2639

# .editorconfig requires lines never have leading spaces, which is constraining how
# this block of test data can be represented and forcing pure ugliness instead.
ONE_FAKE_PLUGIN_LIBRARY = """\
$DATA_NOT_CODE$[
$DATA_NOT_CODE$  {
$DATA_NOT_CODE$    "name": "name1",
$DATA_NOT_CODE$    "authors": "author1",
$DATA_NOT_CODE$    "homepage": "http://example.com",
$DATA_NOT_CODE$    "license": "AGPL-3.0",
$DATA_NOT_CODE$    "version": "1.4.0.1",
$DATA_NOT_CODE$    "shortDescription": "",
$DATA_NOT_CODE$    "description": "This is line 1.\nLine 2.",
$DATA_NOT_CODE$    "url": "https://example.com/not/a/real/plugin.zip",
$DATA_NOT_CODE$    "iconUrl": "https://example.com/not/a/real/plugin.zip"
$DATA_NOT_CODE$  }
$DATA_NOT_CODE$]""".replace("$DATA_NOT_CODE$", "")


class MyHandler(SimpleHTTPRequestHandler):
	def do_GET(self):
		uri = self.path
		if match := re.match(r"/slow/(?P<duration>\d+)\.json", uri):
			seconds = match.groupdict().get('duration', 0)

			print(f"Sleeping for {seconds} seconds...")
			time.sleep(float(seconds))

			self.send_response(200)
			self.send_header("Content-type", "text/json")
			self.end_headers()
			self.wfile.write(ONE_FAKE_PLUGIN_LIBRARY.encode("utf-8"))
			return


def main():
	with socketserver.TCPServer(("", PORT), MyHandler) as httpd:
		print(f"Server running on http://localhost:{PORT}")
		httpd.serve_forever()


if __name__ == "__main__":
	main()
