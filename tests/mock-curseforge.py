#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Minimal stand-in for the CurseForge Core API, for wowam's integration test.

Only the handful of endpoints wowam actually calls are implemented, with the
same response shapes the real service uses.  Addon archives are generated in
memory from a catalog file so the test never has to ship binary fixtures.

The catalog is JSON and is re-read on every request, so a test can simulate a
new addon release by rewriting it between wowam invocations:

    {
      "mods": [
        {
          "id": 3358,
          "slug": "deadly-boss-mods",
          "name": "Deadly Boss Mods (DBM)",
          "summary": "Boss warnings",
          "files": {
            "517": [
              {"id": 100, "gameVersion": "11.0.7",
               "modules": ["DBM-Core", "DBM-Raids"]}
            ]
          }
        }
      ]
    }

Usage: mock-curseforge.py <catalog.json>
       prints "<port>" on stdout once it is listening.
"""

import hashlib
import io
import json
import re
import sys
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

# Fixed timestamp so generated archives - and therefore their checksums - are
# reproducible across runs.
ZIP_TIMESTAMP = (2026, 1, 1, 0, 0, 0)

API_KEY_HEADER = 'x-api-key'

CATALOG_PATH = None


def murmur2(data, seed):
	"""Reference MurmurHash2, transcribed independently of the C helper.

	Having a second implementation here is the point: if wowam's adopt
	command matches a fingerprint computed by this function, the C helper and
	this transcription agree on real file bytes.
	"""
	multiplier = 0x5BD1E995
	rotation = 24
	length = len(data)
	hashed = (seed ^ length) & 0xFFFFFFFF
	index = 0

	while length >= 4:
		block = int.from_bytes(data[index:index + 4], 'little')
		block = (block * multiplier) & 0xFFFFFFFF
		block ^= block >> rotation
		block = (block * multiplier) & 0xFFFFFFFF
		hashed = (hashed * multiplier) & 0xFFFFFFFF
		hashed ^= block
		index += 4
		length -= 4

	if length == 3:
		hashed ^= data[index + 2] << 16
	if length >= 2:
		hashed ^= data[index + 1] << 8
	if length >= 1:
		hashed ^= data[index]
		hashed = (hashed * multiplier) & 0xFFFFFFFF

	hashed ^= hashed >> 13
	hashed = (hashed * multiplier) & 0xFFFFFFFF
	hashed ^= hashed >> 15
	return hashed & 0xFFFFFFFF


def fingerprint(data):
	"""One file's CurseForge fingerprint: whitespace stripped, seed 1."""
	stripped = bytes(byte for byte in data if byte not in (9, 10, 13, 32))
	return murmur2(stripped, 1)


def combine(fingerprints):
	"""Fold per-file fingerprints into the value published for a folder.

	Sorted ascending as unsigned values, decimal representations joined with
	no separator, hashed with seed 1.  Derived by matching real published
	fingerprints; see docs/fingerprinting.org.
	"""
	joined = ''.join(str(f) for f in sorted(fingerprints))
	return murmur2(joined.encode('ascii'), 1)


def module_fingerprint(module):
	"""The folder fingerprint for a module this server generates.

	Each generated folder holds a .toc that lists its .lua, so both of
	wowam's candidate file-set rules select the same two files.
	"""
	return combine([fingerprint(toc_bytes(module)), fingerprint(lua_bytes(module))])


def load_catalog():
	with open(CATALOG_PATH, encoding='utf-8') as handle:
		return json.load(handle)


def find_mod(catalog, mod_id):
	for mod in catalog['mods']:
		if int(mod['id']) == int(mod_id):
			return mod
	return None


def find_mod_by_slug(catalog, slug):
	for mod in catalog['mods']:
		if mod['slug'] == slug:
			return mod
	return None


def toc_bytes(module):
	"""Contents of the .toc file generated for one addon folder."""
	return (
		'## Interface: 110007\r\n'
		'## Title: %s\r\n'
		'## Version: 1.0\r\n'
		'%s.lua\r\n' % (module, module)
	).encode('utf-8')


def lua_bytes(module):
	"""Contents of the .lua file generated for one addon folder."""
	del module
	return b'-- stub\r\n'


def archive_for(file_spec):
	"""The exact bytes this file record serves, so its hashes match."""
	if file_spec.get('evil_paths'):
		return build_evil_archive()

	return build_archive(file_spec)


def build_archive(file_spec):
	"""Builds an addon zip in memory for one file record."""
	buffer = io.BytesIO()

	with zipfile.ZipFile(buffer, 'w', zipfile.ZIP_DEFLATED) as archive:
		for module in file_spec['modules']:
			for name, payload in (
				('%s/%s.toc' % (module, module), toc_bytes(module)),
				('%s/%s.lua' % (module, module), lua_bytes(module)),
			):
				info = zipfile.ZipInfo(name, date_time=ZIP_TIMESTAMP)
				archive.writestr(info, payload)

	return buffer.getvalue()


def file_record(mod, type_id, file_spec, base_url):
	archive = archive_for(file_spec)
	file_id = int(file_spec['id'])

	return {
		'id': file_id,
		'modId': int(mod['id']),
		'displayName': '%s %s' % (mod['name'], file_spec.get('version', '1.0')),
		'fileName': '%s-%s.zip' % (mod['slug'], file_id),
		'fileDate': file_spec.get('date', '2026-01-01T00:00:00Z'),
		'fileLength': len(archive),
		'releaseType': 1,
		'fileStatus': 4,
		'hashes': [
			{'value': hashlib.sha1(archive).hexdigest(), 'algo': 1},
			{'value': hashlib.md5(archive).hexdigest(), 'algo': 2},
		],
		'downloadUrl': None if file_spec.get('no_download') else (
			'%s/files/%s/%s.zip' % (base_url, mod['id'], file_id)
		),
		'gameVersions': [file_spec['gameVersion']],
		'sortableGameVersions': [
			{
				'gameVersionName': file_spec['gameVersion'],
				'gameVersion': file_spec['gameVersion'],
				'gameVersionTypeId': int(type_id),
			}
		],
		'modules': [
			{'name': module, 'fingerprint': module_fingerprint(module)}
			for module in file_spec['modules']
		],
	}


def mod_record(mod, base_url):
	indexes = []
	latest = []

	for type_id, specs in mod.get('files', {}).items():
		for spec in specs:
			indexes.append({
				'gameVersion': spec['gameVersion'],
				'fileId': int(spec['id']),
				'filename': '%s-%s.zip' % (mod['slug'], spec['id']),
				'releaseType': 1,
				'gameVersionTypeId': int(type_id),
			})
			latest.append(file_record(mod, type_id, spec, base_url))

	return {
		'id': int(mod['id']),
		'gameId': 1,
		'classId': 1,
		'name': mod['name'],
		'slug': mod['slug'],
		'summary': mod.get('summary', ''),
		'downloadCount': mod.get('downloadCount', 1234),
		'authors': [{'id': 1, 'name': mod.get('author', 'Someone')}],
		'links': {
			'websiteUrl': 'https://www.curseforge.com/wow/addons/%s' % mod['slug']
		},
		'latestFiles': latest,
		'latestFilesIndexes': indexes,
	}


class Handler(BaseHTTPRequestHandler):
	protocol_version = 'HTTP/1.1'

	def log_message(self, fmt, *args):
		sys.stderr.write('mock: %s\n' % (fmt % args))

	def base_url(self):
		return 'http://%s:%d' % self.server.server_address

	def send_json(self, payload, status=200):
		body = json.dumps(payload).encode('utf-8')
		self.send_response(status)
		self.send_header('Content-Type', 'application/json')
		self.send_header('Content-Length', str(len(body)))
		self.end_headers()
		self.wfile.write(body)

	def send_bytes(self, payload, content_type='application/zip'):
		self.send_response(200)
		self.send_header('Content-Type', content_type)
		self.send_header('Content-Length', str(len(payload)))
		self.end_headers()
		self.wfile.write(payload)

	def send_error_json(self, status, message):
		self.send_json({'error': message}, status)

	def require_key(self):
		key = self.headers.get(API_KEY_HEADER)

		# 'bad-key' is reserved so the test suite can exercise wowam's
		# handling of a rejected key without an unauthenticated request.
		if key and key != 'bad-key':
			return True

		self.send_error_json(403, 'Forbidden: API Key missing or invalid')
		return False

	# -- routing ---------------------------------------------------------

	def do_GET(self):
		parsed = urlparse(self.path)
		path = parsed.path
		query = parse_qs(parsed.query)
		catalog = load_catalog()

		# Archive downloads are plain file fetches and carry no API key.
		match = re.fullmatch(r'/files/(\d+)/(\d+)\.zip', path)
		if match:
			self.serve_archive(catalog, match.group(1), match.group(2))
			return

		# The website's own download route, which serves what the Core API
		# refuses.  WOWAM_WEB_BASE points wowam here.  Also key free: it is
		# not part of the Core API.
		match = re.fullmatch(r'/api/v1/mods/(\d+)/files/(\d+)/download', path)
		if match:
			self.serve_archive(catalog, match.group(1), match.group(2))
			return

		if not self.require_key():
			return

		if path == '/v1/mods/search':
			self.serve_search(catalog, query)
			return

		match = re.fullmatch(r'/v1/mods/(\d+)', path)
		if match:
			mod = find_mod(catalog, match.group(1))
			if mod is None:
				self.send_error_json(404, 'not found')
				return
			self.send_json({'data': mod_record(mod, self.base_url())})
			return

		match = re.fullmatch(r'/v1/mods/(\d+)/files', path)
		if match:
			self.serve_file_list(catalog, match.group(1), query)
			return

		match = re.fullmatch(r'/v1/mods/(\d+)/files/(\d+)', path)
		if match:
			self.serve_file(catalog, match.group(1), match.group(2))
			return

		match = re.fullmatch(r'/v1/mods/(\d+)/files/(\d+)/download-url', path)
		if match:
			self.serve_download_url(catalog, match.group(1), match.group(2))
			return

		self.send_error_json(404, 'no such route: %s' % path)

	def do_POST(self):
		parsed = urlparse(self.path)
		catalog = load_catalog()

		if not self.require_key():
			return

		match = re.fullmatch(r'/v1/fingerprints/fuzzy/(\d+)', parsed.path)
		if match:
			self.serve_fuzzy_fingerprints(catalog)
			return

		match = re.fullmatch(r'/v1/fingerprints/(\d+)', parsed.path)
		if match:
			self.serve_fingerprints(catalog)
			return

		self.send_error_json(404, 'no such route: %s' % parsed.path)

	# -- handlers --------------------------------------------------------

	def serve_search(self, catalog, query):
		slug = query.get('slug', [None])[0]
		type_id = query.get('gameVersionTypeId', [None])[0]
		needle = (query.get('searchFilter', [''])[0] or '').lower()
		results = []

		for mod in catalog['mods']:
			if slug is not None and mod['slug'] != slug:
				continue
			if type_id is not None and str(type_id) not in mod.get('files', {}):
				continue
			if needle and needle not in mod['name'].lower():
				continue
			results.append(mod_record(mod, self.base_url()))

		self.send_json({
			'data': results,
			'pagination': {
				'index': 0,
				'pageSize': len(results),
				'resultCount': len(results),
				'totalCount': len(results),
			},
		})

	def serve_file_list(self, catalog, mod_id, query):
		mod = find_mod(catalog, mod_id)

		if mod is None:
			self.send_error_json(404, 'not found')
			return

		wanted = query.get('gameVersionTypeId', [None])[0]
		records = []

		for type_id, specs in mod.get('files', {}).items():
			if wanted is not None and str(type_id) != str(wanted):
				continue
			for spec in specs:
				records.append(file_record(mod, type_id, spec, self.base_url()))

		self.send_json({'data': records})

	def locate_file(self, catalog, mod_id, file_id):
		mod = find_mod(catalog, mod_id)

		if mod is None:
			return None, None, None

		for type_id, specs in mod.get('files', {}).items():
			for spec in specs:
				if int(spec['id']) == int(file_id):
					return mod, type_id, spec

		return mod, None, None

	def serve_file(self, catalog, mod_id, file_id):
		mod, type_id, spec = self.locate_file(catalog, mod_id, file_id)

		if spec is None:
			self.send_error_json(404, 'not found')
			return

		self.send_json({'data': file_record(mod, type_id, spec, self.base_url())})

	def serve_download_url(self, catalog, mod_id, file_id):
		mod, _type_id, spec = self.locate_file(catalog, mod_id, file_id)

		if spec is None:
			self.send_error_json(404, 'not found')
			return

		if spec.get('never_downloadable'):
			self.send_json({'data': None})
			return

		self.send_json({
			'data': '%s/files/%s/%s.zip' % (self.base_url(), mod['id'], file_id)
		})

	def serve_archive(self, catalog, mod_id, file_id):
		_mod, _type_id, spec = self.locate_file(catalog, mod_id, file_id)

		if spec is None:
			self.send_error_json(404, 'not found')
			return

		self.send_bytes(archive_for(spec))

	def serve_fingerprints(self, catalog):
		length = int(self.headers.get('Content-Length', '0'))
		payload = json.loads(self.rfile.read(length) or b'{}')
		wanted = set(int(value) for value in payload.get('fingerprints', []))
		matches = []
		seen = set()

		for mod in catalog['mods']:
			for type_id, specs in mod.get('files', {}).items():
				for spec in specs:
					# The real endpoint will not answer for a file whose
					# downloadUrl is null, which is why adopt needs the fuzzy
					# endpoint as well; see docs/fingerprinting.org.
					if spec.get('no_download'):
						continue

					record = file_record(mod, type_id, spec, self.base_url())
					hits = [
						module for module in record['modules']
						if module['fingerprint'] in wanted
					]

					if not hits or int(mod['id']) in seen:
						continue

					seen.add(int(mod['id']))
					matches.append({
						'id': int(mod['id']),
						'file': record,
						'latestFiles': [record],
					})

		self.send_json({
			'data': {
				'isCacheBuilt': True,
				'exactMatches': matches,
				'exactFingerprints': sorted(
					module['fingerprint']
					for match in matches
					for module in match['file']['modules']
					if module['fingerprint'] in wanted
				),
				'partialMatches': [],
				'partialMatchFingerprints': {},
				'installedFingerprints': sorted(wanted),
				'unmatchedFingerprints': [],
			}
		})


	def serve_fuzzy_fingerprints(self, catalog):
		"""Match on folder name as well as fingerprint, including files the
		exact endpoint refuses to answer for.

		The request groups fingerprints under a folder name:
		{"gameId": 1, "fingerprints": [{"foldername": "X",
		"fingerprints": [123]}]}.
		"""
		length = int(self.headers.get('Content-Length', '0'))
		payload = json.loads(self.rfile.read(length) or b'{}')

		asked = {}
		for entry in payload.get('fingerprints', []):
			name = entry.get('foldername')
			if name:
				asked[name] = set(int(v) for v in entry.get('fingerprints', []))

		matches = []
		seen = set()

		for mod in catalog['mods']:
			for type_id, specs in mod.get('files', {}).items():
				for spec in specs:
					record = file_record(mod, type_id, spec, self.base_url())
					hit = False

					for module in record['modules']:
						values = asked.get(module['name'])
						if values and module['fingerprint'] in values:
							hit = True
							break

					if not hit or int(mod['id']) in seen:
						continue

					seen.add(int(mod['id']))
					matches.append({
						'id': int(mod['id']),
						'file': record,
						'latestFiles': [record],
					})

		self.send_json({'data': {'fuzzyMatches': matches}})


def build_evil_archive():
	"""An archive that tries to escape the extraction directory."""
	buffer = io.BytesIO()

	with zipfile.ZipFile(buffer, 'w') as archive:
		info = zipfile.ZipInfo('../../escaped/pwned.toc', date_time=ZIP_TIMESTAMP)
		archive.writestr(info, b'## Title: nope\r\n')

	return buffer.getvalue()


def main():
	global CATALOG_PATH

	if len(sys.argv) != 2:
		sys.stderr.write('usage: mock-curseforge.py <catalog.json>\n')
		return 2

	CATALOG_PATH = sys.argv[1]
	server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
	sys.stdout.write('%d\n' % server.server_address[1])
	sys.stdout.flush()
	server.serve_forever()
	return 0


if __name__ == '__main__':
	sys.exit(main())
