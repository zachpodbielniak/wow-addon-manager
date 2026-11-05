#!/usr/bin/env bash
#
# test-wowam.sh - integration test for the wowam command line tool.
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU Affero General Public License as published by the
# Free Software Foundation, either version 3 of the License, or (at your
# option) any later version.
#
# Drives the real wowam script against tests/mock-curseforge.py and a throwaway
# World of Warcraft directory tree.  Nothing here touches the network, the real
# CurseForge API, or the invoking user's config and state directories.

set -o errexit
set -o nounset
set -o pipefail

# CDPATH is set in interactive shells and makes `cd` echo the directory it
# landed in, which would end up inside this substitution.  Clear it.
REPO_ROOT="$(CDPATH='' cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

# The Makefile exports this so the suite follows the debug/release split; the
# release directory is the default for a direct `bash tests/test-wowam.sh`.
BUILD_DIR="${WOWAM_BUILD_DIR:-${REPO_ROOT}/build/release}"
readonly BUILD_DIR
readonly REPO_ROOT

SANDBOX=''
MOCK_PID=''
TESTS_RUN=0
TESTS_FAILED=0
LAST_STATUS=0
LAST_OUTPUT=''

WOW_DIR=''
RETAIL_ADDONS=''
ERA_ADDONS=''
CATALOG=''
TRASH_LOG=''
SSH_LOG=''
FAKE_HOME=''
STEAM_WOW_DIR=''
WOWAM_TEST_SCOPE=''

# --------------------------------------------------------------------------
# Harness
# --------------------------------------------------------------------------

cleanup () {
	if [[ -n ${MOCK_PID} ]] && kill -0 "${MOCK_PID}" 2>/dev/null
	then
		kill "${MOCK_PID}" 2>/dev/null || true
		wait "${MOCK_PID}" 2>/dev/null || true
	fi

	if [[ -n ${SANDBOX} && -d ${SANDBOX} ]]
	then
		rm -rf -- "${SANDBOX}"
	fi
}

bail () {
	printf 'test-wowam: %s\n' "${*}" >&2
	exit 99
}

ok () {
	TESTS_RUN=$((TESTS_RUN + 1))
	printf 'ok %d - %s\n' "${TESTS_RUN}" "${*}"
}

not_ok () {
	TESTS_RUN=$((TESTS_RUN + 1))
	TESTS_FAILED=$((TESTS_FAILED + 1))
	printf 'not ok %d - %s\n' "${TESTS_RUN}" "${*}"
}

check () {
	local description="${1}"
	shift

	if "${@}"
	then
		ok "${description}"
	else
		not_ok "${description}"
	fi
}

dir_exists () {
	[[ -d ${1} ]]
}

dir_missing () {
	[[ ! -d ${1} ]]
}

file_contains () {
	grep -qF -- "${2}" "${1}"
}

file_lacks () {
	! grep -qF -- "${2}" "${1}"
}

# --------------------------------------------------------------------------
# Fixtures
# --------------------------------------------------------------------------

# Writes the mock catalog.  Taking the whole document as one argument keeps
# every test's expectations in one readable place.
write_catalog () {
	printf '%s\n' "${1}" > "${CATALOG}"
}

catalog_initial () {
	cat <<-'JSON'
	{
	  "mods": [
	    {
	      "id": 3358,
	      "slug": "deadly-boss-mods",
	      "name": "Deadly Boss Mods (DBM)",
	      "summary": "Boss warnings",
	      "files": {
	        "517": [
	          {"id": 100, "gameVersion": "11.0.7", "version": "1.0",
	           "modules": ["DBM-Core", "DBM-Raids"]}
	        ]
	      }
	    },
	    {
	      "id": 61284,
	      "slug": "details",
	      "name": "Details! Damage Meter",
	      "summary": "Damage meter",
	      "files": {
	        "517": [
	          {"id": 300, "gameVersion": "11.0.7", "version": "2.0",
	           "modules": ["Details"]}
	        ]
	      }
	    },
	    {
	      "id": 445589,
	      "slug": "questie",
	      "name": "Questie",
	      "summary": "Quest helper",
	      "files": {
	        "67408": [
	          {"id": 400, "gameVersion": "1.15.5", "version": "1.0",
	           "modules": ["Questie"]}
	        ]
	      }
	    },
	    {
	      "id": 900001,
	      "slug": "evil-addon",
	      "name": "Evil Addon",
	      "summary": "Tries to escape",
	      "files": {
	        "517": [
	          {"id": 500, "gameVersion": "11.0.7", "version": "1.0",
	           "modules": ["Evil"], "evil_paths": true}
	        ]
	      }
	    },
	    {
	      "id": 900002,
	      "slug": "no-download-addon",
	      "name": "No Download Addon",
	      "summary": "Opted out of API distribution",
	      "files": {
	        "517": [
	          {"id": 600, "gameVersion": "11.0.7", "version": "1.0",
	           "modules": ["NoDownload"], "no_download": true,
	           "never_downloadable": true}
	        ]
	      }
	    }
	  ]
	}
	JSON
}

# Same catalog, but DBM has published file 200, which renames DBM-Raids to
# DBM-Timers.  This exercises the "drop folders the author removed" path.
catalog_with_dbm_update () {
	catalog_initial |
		python3 -c '
import json, sys
catalog = json.load(sys.stdin)
for mod in catalog["mods"]:
	if mod["slug"] == "deadly-boss-mods":
		mod["files"]["517"].append({
			"id": 200, "gameVersion": "11.1.0", "version": "2.0",
			"modules": ["DBM-Core", "DBM-Timers"],
		})
json.dump(catalog, sys.stdout, indent=2)
'
}

setup_sandbox () {
	SANDBOX="$(mktemp --directory --tmpdir 'wowam-test.XXXXXXXX')"

	WOW_DIR="${SANDBOX}/games/World of Warcraft"
	RETAIL_ADDONS="${WOW_DIR}/_retail_/Interface/AddOns"
	ERA_ADDONS="${WOW_DIR}/_classic_era_/Interface/AddOns"
	CATALOG="${SANDBOX}/catalog.json"
	TRASH_LOG="${SANDBOX}/trash.log"
	SSH_LOG="${SANDBOX}/ssh.log"

	# A second installation in the exact layout a Proton-installed Battle.net
	# produces under Flatpak Steam, used to test path auto-detection.
	FAKE_HOME="${SANDBOX}/home"
	STEAM_WOW_DIR="${FAKE_HOME}/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/compatdata/2555556235/pfx/drive_c/Program Files (x86)/World of Warcraft"

	mkdir -p -- "${RETAIL_ADDONS}" "${ERA_ADDONS}" "${SANDBOX}/bin"
	printf '!Flavor\nwow\n' > "${WOW_DIR}/_retail_/.flavor.info"
	printf '!Flavor\nwow_classic_era\n' > "${WOW_DIR}/_classic_era_/.flavor.info"

	# A directory wowam must ignore rather than guess at.
	mkdir -p -- "${WOW_DIR}/_madeup_/Interface/AddOns"

	# An addon with no CurseForge project, the way Blizzard's own and any
	# hand-installed addon look to adopt.
	mkdir -p -- "${RETAIL_ADDONS}/HandRolledAddon"
	printf '## Interface: 110007\r\n## Title: Hand Rolled\r\n' \
		> "${RETAIL_ADDONS}/HandRolledAddon/HandRolledAddon.toc"

	mkdir -p -- "${STEAM_WOW_DIR}/_retail_/Interface/AddOns"
	printf 'Product Flavor!STRING:0\r\nwow\r\n' \
		> "${STEAM_WOW_DIR}/_retail_/.flavor.info"

	# Stand in for ssh.  Strips the options wowam passes, treats the first
	# bare argument as the destination and the rest as the remote command,
	# then runs that command here.  This exercises the real remote code path,
	# including the quoting, without needing a second machine.
	cat > "${SANDBOX}/bin/fake-ssh" <<-'SHIM'
	#!/usr/bin/env bash
	set -o errexit
	set -o nounset

	# A record of every invocation, so a test can assert that a command did
	# not reach for ssh at all.
	if [[ -n ${WOWAM_TEST_SSH_LOG:-} ]]
	then
		printf '%s\n' "${*}" >> "${WOWAM_TEST_SSH_LOG}"
	fi

	destination=''
	remote_command=''
	close_stdin=0

	while [[ $# -gt 0 ]]
	do
		case ${1} in
			-o | -O | -b | -c | -i | -l | -p)
				shift 2
				;;
			-n)
				# Real ssh redirects stdin from /dev/null for -n, and code
				# that forgets it breaks in ways only a loop reveals.
				close_stdin=1
				shift
				;;
			--)
				shift
				;;
			-*)
				shift
				;;
			*)
				if [[ -z ${destination} ]]
				then
					destination="${1}"
				else
					remote_command="${remote_command:+${remote_command} }${1}"
				fi
				shift
				;;
		esac
	done

	printf '%s :: %s\n' "${destination}" "${remote_command}" \
		>> "${WOWAM_TEST_SSH_LOG}"

	# No command means this was the ControlMaster or -O exit call.
	if [[ -z ${remote_command} ]]
	then
		exit 0
	fi

	if [[ ${close_stdin} -eq 1 ]]
	then
		exec sh -c "${remote_command}" < /dev/null
	fi

	# Without -n, real ssh forwards stdin to the remote command, draining it
	# from the caller whether the command reads it or not.  Reproducing that
	# is what makes this shim catch a forgotten -n inside a read loop.
	if [[ -t 0 ]]
	then
		exec sh -c "${remote_command}"
	fi

	buffer="$(mktemp)"
	cat > "${buffer}"
	status=0
	sh -c "${remote_command}" < "${buffer}" || status=$?
	rm -f -- "${buffer}"
	exit "${status}"
	SHIM
	chmod +x "${SANDBOX}/bin/fake-ssh"

	# Stand in for GNU trash so the delete path is exercised without putting
	# anything in the invoking user's trash can.
	cat > "${SANDBOX}/bin/trash" <<-'SHIM'
	#!/usr/bin/env bash
	set -o errexit
	set -o nounset
	for argument in "$@"
	do
		if [[ ${argument} == '--' ]]
		then
			continue
		fi
		printf '%s\n' "${argument}" >> "${WOWAM_TEST_TRASH_LOG}"
		rm -rf -- "${argument}"
	done
	SHIM
	chmod +x "${SANDBOX}/bin/trash"

	write_catalog "$(catalog_initial)"

	export XDG_CONFIG_HOME="${SANDBOX}/config"
	export XDG_STATE_HOME="${SANDBOX}/state"
	export XDG_CACHE_HOME="${SANDBOX}/cache"
	export WOWAM_TEST_TRASH_LOG="${TRASH_LOG}"
	export WOWAM_TEST_SSH_LOG="${SSH_LOG}"
	export WOWAM_API_KEY='test-key'
	export WOWAM_WOW_PATH="${WOW_DIR}"
	export PATH="${SANDBOX}/bin:${BUILD_DIR}:${PATH}"

	mkdir -p -- "${XDG_CONFIG_HOME}" "${XDG_STATE_HOME}"
}

start_mock () {
	local port_file="${SANDBOX}/port"
	local attempt=0
	local port

	python3 "${REPO_ROOT}/tests/mock-curseforge.py" "${CATALOG}" \
		> "${port_file}" 2> "${SANDBOX}/mock.log" &
	MOCK_PID=$!

	# Wait up to ten seconds for the server to publish its port.
	while [[ ${attempt} -lt 100 && ! -s ${port_file} ]]
	do
		if ! kill -0 "${MOCK_PID}" 2>/dev/null
		then
			cat "${SANDBOX}/mock.log" >&2
			bail 'mock server died on startup'
		fi

		sleep 0.1
		attempt=$((attempt + 1))
	done

	if [[ ! -s ${port_file} ]]
	then
		bail 'mock server never reported a port'
	fi

	port="$(cat "${port_file}")"
	export WOWAM_API_BASE="http://127.0.0.1:${port}"
	# The website download route lives on the same mock, under /api/v1.
	export WOWAM_WEB_BASE="http://127.0.0.1:${port}"
}

# Runs wowam, capturing stdout and stderr together, and reports its status in
# ${LAST_STATUS} and its output in ${LAST_OUTPUT}.
run_wowam () {
	LAST_STATUS=0
	LAST_OUTPUT="$(wowam "${@}" 2>&1)" || LAST_STATUS=$?
	printf '%s\n' "${LAST_OUTPUT}" > "${SANDBOX}/last-output.txt"
}

# State is scoped per machine: local/ for this one, hosts/<host>/ for a
# remote one.  WOWAM_TEST_SCOPE lets the ssh group look in the right place.
# Loads the mock server as a Python module and runs a snippet against it, so
# the suite can compare wowam's C implementation with the mock's independent
# Python one.  Extra arguments arrive as sys.argv[1], sys.argv[2], ... since
# python3 -c puts '-c' in sys.argv[0].
mock_python () {
	local snippet="${1}"
	shift

	python3 -c "
import importlib.util, sys
spec = importlib.util.spec_from_file_location('mock', '${REPO_ROOT}/tests/mock-curseforge.py')
mock = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mock)
${snippet}
" "${@}"
}

state_file () {
	printf '%s\n' "${XDG_STATE_HOME}/wowam/${WOWAM_TEST_SCOPE:-local}/${1}.yaml"
}

# --------------------------------------------------------------------------
# Tests
# --------------------------------------------------------------------------

test_help_and_license () {
	run_wowam --help
	check 'help exits zero' test "${LAST_STATUS}" -eq 0
	check 'help lists commands' file_contains "${SANDBOX}/last-output.txt" 'install <id|slug>'
	check 'help shows examples' file_contains "${SANDBOX}/last-output.txt" 'Examples:'

	run_wowam --license
	check 'license exits zero' test "${LAST_STATUS}" -eq 0
	check 'license names AGPL' file_contains "${SANDBOX}/last-output.txt" 'GNU Affero General Public License'

	run_wowam --version
	check 'version exits zero' test "${LAST_STATUS}" -eq 0

	run_wowam not-a-command
	check 'unknown command fails' test "${LAST_STATUS}" -ne 0
}

test_flavors () {
	run_wowam flavors
	check 'flavors exits zero' test "${LAST_STATUS}" -eq 0
	check 'flavors finds retail' file_contains "${SANDBOX}/last-output.txt" '_retail_'
	check 'flavors finds classic era' file_contains "${SANDBOX}/last-output.txt" '_classic_era_'
	check 'flavors maps retail type id' file_contains "${SANDBOX}/last-output.txt" '517'
	check 'flavors maps era type id' file_contains "${SANDBOX}/last-output.txt" '67408'
	check 'flavors flags unknown directory' file_contains "${SANDBOX}/last-output.txt" 'unrecognised'

	# Two flavors are installed, so a command that needs one must refuse to
	# pick for the user.
	run_wowam list
	check 'ambiguous flavor is rejected' test "${LAST_STATUS}" -ne 0
	check 'ambiguity names --flavor' file_contains "${SANDBOX}/last-output.txt" '--flavor'
}

test_search () {
	run_wowam --flavor retail search 'Deadly'
	check 'search exits zero' test "${LAST_STATUS}" -eq 0
	check 'search finds dbm' file_contains "${SANDBOX}/last-output.txt" 'deadly-boss-mods'
	check 'search prints project id' file_contains "${SANDBOX}/last-output.txt" '3358'

	run_wowam --flavor retail search 'nothing-matches-this'
	check 'empty search exits zero' test "${LAST_STATUS}" -eq 0
	check 'empty search says so' file_contains "${SANDBOX}/last-output.txt" 'no addons matching'

	# Questie only publishes for Classic Era, so retail must not see it.
	run_wowam --flavor retail search 'Questie'
	check 'search respects flavor' file_contains "${SANDBOX}/last-output.txt" 'no addons matching'

	run_wowam --flavor classic_era search 'Questie'
	check 'classic era search finds questie' file_contains "${SANDBOX}/last-output.txt" 'questie'
}

test_info () {
	run_wowam --flavor retail info deadly-boss-mods
	check 'info by slug exits zero' test "${LAST_STATUS}" -eq 0
	check 'info prints name' file_contains "${SANDBOX}/last-output.txt" 'Deadly Boss Mods (DBM)'
	check 'info prints file id' file_contains "${SANDBOX}/last-output.txt" '100'

	run_wowam --flavor retail info 3358
	check 'info by id exits zero' test "${LAST_STATUS}" -eq 0

	run_wowam --flavor retail info no-such-addon-anywhere
	check 'info on unknown slug fails' test "${LAST_STATUS}" -ne 0
}

test_dry_run_install () {
	run_wowam --flavor retail --dry-run install deadly-boss-mods
	check 'dry run install exits zero' test "${LAST_STATUS}" -eq 0
	check 'dry run says it would download' file_contains "${SANDBOX}/last-output.txt" 'would download'
	check 'dry run creates no folder' dir_missing "${RETAIL_ADDONS}/DBM-Core"
	check 'dry run writes no state file' test '!' -e "$(state_file '_retail_')"
}

test_install () {
	run_wowam --flavor retail install deadly-boss-mods
	check 'install exits zero' test "${LAST_STATUS}" -eq 0
	check 'install creates DBM-Core' dir_exists "${RETAIL_ADDONS}/DBM-Core"
	check 'install creates DBM-Raids' dir_exists "${RETAIL_ADDONS}/DBM-Raids"
	check 'install writes the toc' test -f "${RETAIL_ADDONS}/DBM-Core/DBM-Core.toc"

	local state
	state="$(state_file '_retail_')"

	check 'state file exists' test -f "${state}"
	check 'state records the project' file_contains "${state}" '3358'
	check 'state records the file' file_contains "${state}" '100'
	check 'state records both folders' file_contains "${state}" 'DBM-Raids'

	run_wowam --flavor retail list
	check 'list shows the addon' file_contains "${SANDBOX}/last-output.txt" 'deadly-boss-mods'

	run_wowam --flavor retail outdated
	check 'nothing is outdated yet' file_contains "${SANDBOX}/last-output.txt" 'up to date'
}

test_update () {
	write_catalog "$(catalog_with_dbm_update)"

	run_wowam --flavor retail outdated
	check 'outdated exits zero' test "${LAST_STATUS}" -eq 0
	check 'outdated reports the new file' file_contains "${SANDBOX}/last-output.txt" '200'

	run_wowam --flavor retail update
	check 'update exits zero' test "${LAST_STATUS}" -eq 0
	check 'update keeps DBM-Core' dir_exists "${RETAIL_ADDONS}/DBM-Core"
	check 'update adds DBM-Timers' dir_exists "${RETAIL_ADDONS}/DBM-Timers"
	check 'update drops the renamed folder' dir_missing "${RETAIL_ADDONS}/DBM-Raids"

	local state
	state="$(state_file '_retail_')"

	check 'state records the new file' file_contains "${state}" '200'

	run_wowam --flavor retail outdated
	check 'nothing outdated after update' file_contains "${SANDBOX}/last-output.txt" 'up to date'

	# Updating a name wowam does not manage must warn, not crash.
	run_wowam --flavor retail update not-managed-here
	check 'update of unmanaged addon warns' file_contains "${SANDBOX}/last-output.txt" 'not managed'

	# Put the catalogue back so later groups start from a known release.
	write_catalog "$(catalog_initial)"
}

test_flavor_isolation () {
	run_wowam --flavor classic_era install questie
	check 'classic era install exits zero' test "${LAST_STATUS}" -eq 0
	check 'classic era folder created' dir_exists "${ERA_ADDONS}/Questie"
	check 'retail is untouched' dir_missing "${RETAIL_ADDONS}/Questie"
	check 'classic era has its own state' test -f "$(state_file '_classic_era_')"

	run_wowam --flavor retail list
	check 'retail list omits questie' bash -c '! grep -qF questie "'"${SANDBOX}"'/last-output.txt"'
}

test_adopt () {
	# Install Details, then forget it, leaving its folder on disk exactly as a
	# foreign addon manager would have.
	run_wowam --flavor retail install details
	check 'details installed' dir_exists "${RETAIL_ADDONS}/Details"

	WOWAM_KEY='details' yq -i 'del(.addons[strenv(WOWAM_KEY)])' "$(state_file '_retail_')"

	run_wowam --flavor retail --dry-run adopt
	check 'dry run adopt exits zero' test "${LAST_STATUS}" -eq 0
	check 'dry run adopt identifies details' file_contains "${SANDBOX}/last-output.txt" 'Details! Damage Meter'
	check 'dry run adopt writes no state' bash -c '! grep -qF "61284" "'"$(state_file '_retail_')"'"'

	run_wowam --flavor retail adopt
	check 'adopt exits zero' test "${LAST_STATUS}" -eq 0
	check 'adopt claims details' file_contains "$(state_file '_retail_')" '61284'
	check 'adopt reports what it could not claim' \
		file_contains "${SANDBOX}/last-output.txt" '1 folder(s) still unmanaged'
	check 'adopt left the unmatched folder alone' \
		dir_exists "${RETAIL_ADDONS}/HandRolledAddon"
	check 'adopt did not claim the unmatched folder' \
		bash -c '! grep -qsF "HandRolledAddon" "'"$(state_file '_retail_')"'"'

	run_wowam --flavor retail adopt
	check 'second adopt matches nothing new' \
		file_contains "${SANDBOX}/last-output.txt" 'CurseForge matched 0 file(s)'
}

test_fingerprint_helper () {
	# The fingerprint wowam computes locally must equal the one the mock
	# server derived from an independent MurmurHash2 implementation, which is
	# what made the adopt test above match.
	run_wowam fingerprint "${RETAIL_ADDONS}/Details/Details.toc"
	check 'fingerprint exits zero' test "${LAST_STATUS}" -eq 0

	local printed
	local expected

	printed="$(wowam --quiet fingerprint "${RETAIL_ADDONS}/Details/Details.toc")"
	expected="$(mock_python 'print(mock.fingerprint(open(sys.argv[1], "rb").read()))' \
		"${RETAIL_ADDONS}/Details/Details.toc")"
	check 'C and Python per-file fingerprints agree' test "${printed}" = "${expected}"

	# The folder fingerprint is the value the server actually matches, so the
	# two implementations have to agree on that too - under both of wowam's
	# candidate file-set rules, which coincide for a generated addon.
	expected="$(mock_python 'print(mock.module_fingerprint("Details"))')"

	printed="$(wowam --quiet fingerprint --addon "${RETAIL_ADDONS}/Details")"
	check 'C and Python folder fingerprints agree (--addon)' \
		test "${printed}" = "${expected}"

	printed="$(wowam --quiet fingerprint --folder "${RETAIL_ADDONS}/Details")"
	check 'C and Python folder fingerprints agree (--folder)' \
		test "${printed}" = "${expected}"
}

test_remove () {
	: > "${TRASH_LOG}"

	run_wowam --flavor retail --yes remove deadly-boss-mods
	check 'remove exits zero' test "${LAST_STATUS}" -eq 0
	check 'remove deletes DBM-Core' dir_missing "${RETAIL_ADDONS}/DBM-Core"
	check 'remove deletes DBM-Timers' dir_missing "${RETAIL_ADDONS}/DBM-Timers"
	check 'remove prefers trash' file_contains "${TRASH_LOG}" 'DBM-Core'
	check 'remove forgets the addon' bash -c '! grep -qF "deadly-boss-mods" "'"$(state_file '_retail_')"'"'
	check 'remove leaves other addons alone' dir_exists "${RETAIL_ADDONS}/Details"

	run_wowam --flavor retail remove never-installed
	check 'removing an unknown addon fails' test "${LAST_STATUS}" -ne 0
}

test_hostile_archive () {
	run_wowam --flavor retail install evil-addon
	check 'traversal archive is rejected' test "${LAST_STATUS}" -ne 0
	check 'rejection explains itself' file_contains "${SANDBOX}/last-output.txt" 'unsafe path'
	check 'nothing escaped the AddOns directory' dir_missing "${SANDBOX}/games/escaped"
	check 'nothing escaped into the flavor' dir_missing "${WOW_DIR}/_retail_/Interface/escaped"
}

test_undistributable_file () {
	run_wowam --flavor retail install no-download-addon
	check 'undistributable file fails cleanly' test "${LAST_STATUS}" -ne 0
	check 'message points at curseforge.com' file_contains "${SANDBOX}/last-output.txt" 'curseforge.com'
	check 'message offers the opt-in' \
		file_contains "${SANDBOX}/last-output.txt" '--allow-web-download'
	# A 403 from /download-url means the file is not API distributable, not
	# that the key is bad; saying otherwise sends the reader to the console.
	check 'message does not blame the api key' \
		bash -c '! grep -qF "rejected the API key" "'"${SANDBOX}/last-output.txt"'"'
	check 'no partial folder was left behind' dir_missing "${RETAIL_ADDONS}/NoDownload"
}

# An addon whose author disabled third party API distribution: the exact
# fingerprint endpoint will not answer for it, so adopt has to fall through to
# the fuzzy endpoint, and installing it needs an explicit opt-in.
test_opted_out_addon () {
	run_wowam --flavor retail --allow-web-download install no-download-addon
	check 'opt-in install exits zero' test "${LAST_STATUS}" -eq 0
	check 'opt-in install creates the folder' dir_exists "${RETAIL_ADDONS}/NoDownload"
	check 'opt-in install records the file' \
		file_contains "$(state_file '_retail_')" '900002'

	# Forget it, the way a foreign addon manager would leave it.
	WOWAM_KEY='no-download-addon' yq -i 'del(.addons[strenv(WOWAM_KEY)])' \
		"$(state_file '_retail_')"

	run_wowam --flavor retail adopt
	check 'adopt exits zero with an opted-out folder' test "${LAST_STATUS}" -eq 0
	check 'the exact endpoint does not claim it' \
		file_contains "${SANDBOX}/last-output.txt" 'CurseForge matched 0 file(s)'
	check 'adopt asks the fuzzy endpoint' \
		file_contains "${SANDBOX}/last-output.txt" 'fuzzy endpoint'
	check 'the fuzzy endpoint claims it' \
		file_contains "$(state_file '_retail_')" '900002'
	check 'the folder is attributed to the right project' \
		file_contains "$(state_file '_retail_')" 'NoDownload'

	# The environment variable is the same opt-in as the option.
	run_wowam --flavor retail remove no-download-addon
	WOWAM_ALLOW_WEB_DOWNLOAD=1 run_wowam --flavor retail install no-download-addon
	check 'the environment variable opts in too' test "${LAST_STATUS}" -eq 0
	check 'and installs the folder' dir_exists "${RETAIL_ADDONS}/NoDownload"
	run_wowam --flavor retail remove no-download-addon
}

test_backup () {
	local archive="${SANDBOX}/backup.tar.zst"

	run_wowam --flavor retail backup "${archive}"
	check 'backup exits zero' test "${LAST_STATUS}" -eq 0
	check 'backup writes the archive' test -s "${archive}"
	check 'backup reports the folder count' \
		file_contains "${SANDBOX}/last-output.txt" 'folders'

	# Everything lives under one prefix, which is what makes extraction
	# checkable.
	tar -tf "${archive}" > "${SANDBOX}/members.txt" 2>/dev/null
	check 'archive carries a manifest' \
		file_contains "${SANDBOX}/members.txt" 'wowam-backup/manifest.yaml'
	check 'archive carries the state' \
		file_contains "${SANDBOX}/members.txt" 'wowam-backup/state.yaml'
	check 'archive carries the addons' \
		file_contains "${SANDBOX}/members.txt" 'wowam-backup/AddOns/Details'
	check 'archive has nothing outside the prefix' \
		bash -c '! grep -qv "^wowam-backup" "'"${SANDBOX}"'/members.txt"'

	tar -xOf "${archive}" wowam-backup/manifest.yaml > "${SANDBOX}/manifest.txt" 2>/dev/null
	check 'manifest names the flavor' file_contains "${SANDBOX}/manifest.txt" 'flavor: retail'
	check 'manifest names the host' file_contains "${SANDBOX}/manifest.txt" 'host: local'

	# A backup that silently replaces the previous one is not a backup.
	run_wowam --flavor retail backup "${archive}"
	check 'backup refuses to clobber' test "${LAST_STATUS}" -ne 0
	check 'clobber refusal says so' file_contains "${SANDBOX}/last-output.txt" 'already exists'

	run_wowam --flavor retail backup "${SANDBOX}/backup.zip"
	check 'backup refuses an unknown extension' test "${LAST_STATUS}" -ne 0

	# With no name it picks one, and the name says what it holds.
	( cd "${SANDBOX}" && wowam --flavor retail backup >/dev/null 2>&1 )
	check 'backup names the file itself' \
		bash -c 'ls "'"${SANDBOX}"'"/wowam-local-_retail_-*.tar.zst >/dev/null 2>&1'

	run_wowam --flavor retail --dry-run backup "${SANDBOX}/dry.tar.gz"
	check 'dry run backup writes nothing' test '!' -e "${SANDBOX}/dry.tar.gz"
}

test_restore () {
	local archive="${SANDBOX}/backup.tar.zst"
	local target="${WOW_DIR}/_retail_/Interface/AddOns"

	# Something only the destination has, to prove restore leaves unrelated
	# addons alone.
	mkdir -p "${target}/Blizzard_TimeManager"
	printf 'keep\n' > "${target}/Blizzard_TimeManager/keep.txt"

	rm -rf "${target}/Details"

	run_wowam --flavor retail --dry-run restore "${archive}"
	check 'dry run restore exits zero' test "${LAST_STATUS}" -eq 0
	check 'dry run restore lists folders' \
		file_contains "${SANDBOX}/last-output.txt" 'would restore Details'
	check 'dry run restore writes nothing' dir_missing "${target}/Details"

	run_wowam --flavor retail --yes restore "${archive}"
	check 'restore exits zero' test "${LAST_STATUS}" -eq 0
	check 'restore recreates the folder' dir_exists "${target}/Details"
	check 'restore leaves other addons alone' \
		test -f "${target}/Blizzard_TimeManager/keep.txt"

	run_wowam --flavor retail restore "${SANDBOX}/nonexistent.tar"
	check 'restore of a missing file fails' test "${LAST_STATUS}" -ne 0

	# A tar whose members sit outside the prefix must be refused outright.
	mkdir -p "${SANDBOX}/evil"
	printf 'nope\n' > "${SANDBOX}/evil/payload"
	tar -cf "${SANDBOX}/evil.tar" -C "${SANDBOX}/evil" \
		--transform='s,^payload,../escaped.lua,' payload 2>/dev/null
	run_wowam --flavor retail --yes restore "${SANDBOX}/evil.tar"
	check 'restore refuses an unsafe archive' test "${LAST_STATUS}" -ne 0
	check 'unsafe refusal says so' file_contains "${SANDBOX}/last-output.txt" 'unsafe path'
	check 'nothing escaped the sandbox' test '!' -e "${SANDBOX}/escaped.lua"

	# Without a terminal there is nobody to answer, so an unconfirmed
	# restore must decline rather than assume yes.
	rm -rf "${target}/Details"
	run_wowam --flavor retail restore "${archive}"
	check 'unconfirmed restore declines' \
		file_contains "${SANDBOX}/last-output.txt" 'cancelled'
	check 'declined restore wrote nothing' dir_missing "${target}/Details"

	run_wowam --flavor retail --yes restore "${archive}"
	check 'restore after decline still works' dir_exists "${target}/Details"
}

test_restore_across_flavors () {
	local archive="${SANDBOX}/backup.tar.zst"

	# A retail backup restored into Classic Era would install addons for the
	# wrong client; it is allowed but must say so.
	run_wowam --flavor classic_era --yes restore "${archive}"
	check 'cross-flavor restore warns' \
		file_contains "${SANDBOX}/last-output.txt" 'archive is for flavor'
	check 'cross-flavor restore still works' \
		dir_exists "${ERA_ADDONS}/Details"

	rm -rf "${ERA_ADDONS}/Details" "${ERA_ADDONS}/DBM-Core" "${ERA_ADDONS}/DBM-Raids"
}

test_sync () {
	local other="${SANDBOX}/other"
	local other_addons="${other}/_retail_/Interface/AddOns"

	mkdir -p "${other_addons}"
	printf 'Product Flavor!STRING:0\r\nwow\r\n' > "${other}/_retail_/.flavor.info"

	export WOWAM_SSH="${SANDBOX}/bin/fake-ssh"

	run_wowam --flavor retail --dry-run sync \
		--from local --from-path "${WOW_DIR}" \
		--to synchost --to-path "${other}"
	check 'dry run sync exits zero' test "${LAST_STATUS}" -eq 0
	check 'dry run sync names both ends' \
		file_contains "${SANDBOX}/last-output.txt" 'local'
	check 'dry run sync writes nothing' dir_missing "${other_addons}/Details"

	run_wowam --flavor retail --yes sync \
		--from local --from-path "${WOW_DIR}" \
		--to synchost --to-path "${other}"
	check 'sync exits zero' test "${LAST_STATUS}" -eq 0
	check 'sync copies a folder' dir_exists "${other_addons}/Details"
	check 'sync copies the toc' test -f "${other_addons}/Details/Details.toc"
	check 'sync used ssh for the destination' file_contains "${SSH_LOG}" 'synchost ::'

	# Two names for the same installation is a mistake worth catching.
	run_wowam --flavor retail --yes sync --from local --to local
	check 'sync refuses identical ends' test "${LAST_STATUS}" -ne 0

	run_wowam --flavor retail --yes sync --from local --from-path "${WOW_DIR}"
	check 'sync needs a destination' test "${LAST_STATUS}" -ne 0

	# Back the other way, to prove the remote side can be the source too.
	rm -rf "${RETAIL_ADDONS}/Details"
	run_wowam --flavor retail --yes sync \
		--from synchost --from-path "${other}" \
		--to local --to-path "${WOW_DIR}"
	check 'reverse sync exits zero' test "${LAST_STATUS}" -eq 0
	check 'reverse sync restored the folder' dir_exists "${RETAIL_ADDONS}/Details"

	unset WOWAM_SSH
}

test_auto_detection () {
	local saved="${WOWAM_WOW_PATH}"

	unset WOWAM_WOW_PATH

	# The fake HOME holds exactly one installation, in the Flatpak Steam
	# Proton layout, so detect must find it and the other commands must use
	# it without being told where it is.
	HOME="${FAKE_HOME}" run_wowam detect
	check 'detect exits zero' test "${LAST_STATUS}" -eq 0
	check 'detect finds the flatpak steam install' \
		file_contains "${SANDBOX}/last-output.txt" 'com.valvesoftware.Steam'
	check 'detect reports the wow directory' \
		file_contains "${SANDBOX}/last-output.txt" 'World of Warcraft'

	HOME="${FAKE_HOME}" run_wowam flavors
	check 'auto-detected path is used' test "${LAST_STATUS}" -eq 0
	check 'auto-detected install has retail' \
		file_contains "${SANDBOX}/last-output.txt" '_retail_'
	check 'flavor.info product is reported' \
		file_contains "${SANDBOX}/last-output.txt" 'wow'

	# An empty HOME has nothing to find, and the error must say so rather
	# than reporting a missing directory.
	HOME="${SANDBOX}/empty-home" run_wowam detect
	check 'detect fails when nothing is installed' test "${LAST_STATUS}" -ne 0
	check 'detect says nothing was found' \
		file_contains "${SANDBOX}/last-output.txt" 'no World of Warcraft installation found'

	export WOWAM_WOW_PATH="${saved}"
}

test_flavor_info_product () {
	run_wowam --wow-path "${WOW_DIR}" flavors
	check 'product code is shown for retail' \
		file_contains "${SANDBOX}/last-output.txt" 'wow'

	# With the marker file gone the flavor has to come from the directory
	# name, and wowam must say that is what happened.
	mv -- "${WOW_DIR}/_classic_era_/.flavor.info" "${SANDBOX}/era-flavor.info"
	run_wowam --wow-path "${WOW_DIR}" flavors
	check 'missing flavor.info still resolves the flavor' \
		file_contains "${SANDBOX}/last-output.txt" 'classic_era'
	check 'missing flavor.info is flagged' \
		file_contains "${SANDBOX}/last-output.txt" 'inferred from the directory name'
	mv -- "${SANDBOX}/era-flavor.info" "${WOW_DIR}/_classic_era_/.flavor.info"

	# A product code wowam does not know must not override a directory name
	# that it does.
	printf 'Product Flavor!STRING:0\r\nwow_from_the_future\r\n' \
		> "${SANDBOX}/odd-flavor.info"
	mv -- "${WOW_DIR}/_retail_/.flavor.info" "${SANDBOX}/retail-flavor.info"
	cp -- "${SANDBOX}/odd-flavor.info" "${WOW_DIR}/_retail_/.flavor.info"
	run_wowam --wow-path "${WOW_DIR}" flavors
	check 'unknown product falls back to the directory name' \
		file_contains "${SANDBOX}/last-output.txt" 'retail'
	mv -- "${SANDBOX}/retail-flavor.info" "${WOW_DIR}/_retail_/.flavor.info"
}

# WoW Forever sits beside retail in its own _forever_ directory, and its
# .flavor.info product code is "wowf" rather than following the wow_ pattern.
# A separate tree keeps the shared fixture's two flavors untouched.
test_forever_flavor () {
	local tree="${SANDBOX}/forever-wow"

	mkdir -p -- "${tree}/_retail_/Interface/AddOns" \
		"${tree}/_forever_/Interface/AddOns"
	printf 'Product Flavor!STRING:0\r\nwow\r\n' > "${tree}/_retail_/.flavor.info"
	printf 'Product Flavor!STRING:0\r\nwowf\r\n' > "${tree}/_forever_/.flavor.info"

	run_wowam --wow-path "${tree}" flavors
	check 'forever flavor is recognised' \
		file_contains "${SANDBOX}/last-output.txt" 'forever'
	check 'forever maps to its type id' \
		file_contains "${SANDBOX}/last-output.txt" '88568'
	check 'forever is not flagged unrecognised' \
		file_lacks "${SANDBOX}/last-output.txt" 'unrecognised'

	run_wowam --wow-path "${tree}" --flavor forever list
	check 'forever resolves by key' test "${LAST_STATUS}" -eq 0

	# Without the marker file the directory name alone must still do.
	rm -f -- "${tree}/_forever_/.flavor.info"
	run_wowam --wow-path "${tree}" --flavor _forever_ list
	check 'forever resolves by directory name' test "${LAST_STATUS}" -eq 0
}

# Everything below runs through the fake ssh, so it covers resolve_host, the
# shell quoting, and every fs_* helper in its remote form.
test_ssh_flavors () {
	export WOWAM_SSH="${SANDBOX}/bin/fake-ssh"
	export WOWAM_TEST_SCOPE='hosts/testhost'
	: > "${SSH_LOG}"

	run_wowam --host testhost flavors
	check 'remote flavors exits zero' test "${LAST_STATUS}" -eq 0
	check 'remote flavors names the host' \
		file_contains "${SANDBOX}/last-output.txt" 'host:  testhost'
	check 'remote flavors finds retail' \
		file_contains "${SANDBOX}/last-output.txt" '_retail_'
	check 'remote flavors finds classic era' \
		file_contains "${SANDBOX}/last-output.txt" '_classic_era_'
	check 'ssh was actually used' file_contains "${SSH_LOG}" 'testhost ::'

	# 'local' in the host position must mean this machine, so that a config
	# file with a host in it can be overridden.
	run_wowam --host local flavors
	check 'host local means this machine' \
		file_contains "${SANDBOX}/last-output.txt" 'host:  local'
}

test_ssh_install () {
	run_wowam --host testhost --flavor retail install deadly-boss-mods
	check 'remote install exits zero' test "${LAST_STATUS}" -eq 0
	check 'remote install creates DBM-Core' dir_exists "${RETAIL_ADDONS}/DBM-Core"
	check 'remote install creates DBM-Raids' dir_exists "${RETAIL_ADDONS}/DBM-Raids"
	check 'remote install writes the toc' \
		test -f "${RETAIL_ADDONS}/DBM-Core/DBM-Core.toc"
	check 'remote state is host scoped' test -f "$(state_file '_retail_')"
	check 'remote state records the host' \
		file_contains "$(state_file '_retail_')" 'testhost'

	run_wowam --host testhost --flavor retail list
	check 'remote list shows the addon' \
		file_contains "${SANDBOX}/last-output.txt" 'deadly-boss-mods'

	run_wowam --host testhost --flavor retail outdated
	check 'remote outdated is clean' \
		file_contains "${SANDBOX}/last-output.txt" 'up to date'
}

test_ssh_update () {
	write_catalog "$(catalog_with_dbm_update)"

	run_wowam --host testhost --flavor retail update
	check 'remote update exits zero' test "${LAST_STATUS}" -eq 0
	check 'remote update adds DBM-Timers' dir_exists "${RETAIL_ADDONS}/DBM-Timers"
	check 'remote update drops the renamed folder' \
		dir_missing "${RETAIL_ADDONS}/DBM-Raids"
	check 'remote state advanced' file_contains "$(state_file '_retail_')" '200'

	write_catalog "$(catalog_initial)"
}

test_ssh_adopt () {
	# Install, then forget, leaving the folder on disk unmanaged.  This is the
	# path that fetches every .toc in one tar stream, so it covers
	# fs_stage_tocs as well as the fingerprint round trip.
	run_wowam --host testhost --flavor retail install details
	check 'remote details installed' dir_exists "${RETAIL_ADDONS}/Details"

	WOWAM_KEY='details' yq -i 'del(.addons[strenv(WOWAM_KEY)])' \
		"$(state_file '_retail_')"

	run_wowam --host testhost --flavor retail adopt
	check 'remote adopt exits zero' test "${LAST_STATUS}" -eq 0
	check 'remote adopt claims details' \
		file_contains "$(state_file '_retail_')" '61284'
	check 'remote adopt staged the toc files' \
		file_contains "${SSH_LOG}" 'tar -czf'
}

test_ssh_remove () {
	: > "${TRASH_LOG}"

	run_wowam --host testhost --flavor retail --yes remove deadly-boss-mods
	check 'remote remove exits zero' test "${LAST_STATUS}" -eq 0
	check 'remote remove deletes DBM-Core' dir_missing "${RETAIL_ADDONS}/DBM-Core"
	check 'remote remove deletes DBM-Timers' dir_missing "${RETAIL_ADDONS}/DBM-Timers"
	check 'remote remove used trash' file_contains "${TRASH_LOG}" 'DBM-Core'
	check 'remote remove left details alone' dir_exists "${RETAIL_ADDONS}/Details"
}

test_ssh_state_isolation () {
	local remote_state
	local local_state

	remote_state="$(state_file '_retail_')"
	local_state="${XDG_STATE_HOME}/wowam/local/_retail_.yaml"

	check 'remote state lives under hosts/' \
		bash -c '[[ "'"${remote_state}"'" == *"/hosts/testhost/"* ]]'
	check 'the two state files are different paths' \
		bash -c '[[ "'"${remote_state}"'" != "'"${local_state}"'" ]]'
	check 'remote state names the host' \
		file_contains "${remote_state}" 'host: testhost'
	check 'local state does not name the host' \
		bash -c '! grep -qsF "host: testhost" "'"${local_state}"'"'
}

test_ssh_unreachable () {
	# A shim that always fails stands in for a host that is down.
	printf '#!/usr/bin/env bash\nexit 255\n' > "${SANDBOX}/bin/dead-ssh"
	chmod +x "${SANDBOX}/bin/dead-ssh"

	WOWAM_SSH="${SANDBOX}/bin/dead-ssh" run_wowam --host nowhere flavors
	check 'unreachable host fails' test "${LAST_STATUS}" -ne 0
	check 'unreachable host says so' \
		file_contains "${SANDBOX}/last-output.txt" 'cannot reach'
}

test_ssh_cleanup () {
	unset WOWAM_SSH
	unset WOWAM_TEST_SCOPE
	WOWAM_TEST_SCOPE=''
	ok 'ssh overrides cleared'
}

test_missing_api_key () {
	local saved="${WOWAM_API_KEY}"

	unset WOWAM_API_KEY
	run_wowam --flavor retail search 'anything'
	check 'missing api key fails' test "${LAST_STATUS}" -ne 0
	check 'missing api key points at the console' file_contains "${SANDBOX}/last-output.txt" 'console.curseforge.com'
	export WOWAM_API_KEY="${saved}"
}

test_rejected_api_key () {
	local saved="${WOWAM_API_KEY}"

	# The mock rejects this particular key with HTTP 403, the same way the
	# real API answers a revoked or mistyped one.
	export WOWAM_API_KEY='bad-key'
	run_wowam --flavor retail search 'anything'
	check 'rejected api key fails' test "${LAST_STATUS}" -ne 0
	check 'rejection mentions the key' file_contains "${SANDBOX}/last-output.txt" 'rejected the API key'
	export WOWAM_API_KEY="${saved}"
}

test_missing_wow_path () {
	local saved="${WOWAM_WOW_PATH}"

	export WOWAM_WOW_PATH="${SANDBOX}/does-not-exist"
	run_wowam flavors
	check 'missing wow path fails' test "${LAST_STATUS}" -ne 0
	check 'missing wow path says which' file_contains "${SANDBOX}/last-output.txt" 'not a directory'
	export WOWAM_WOW_PATH="${saved}"
}

test_config_file () {
	local saved_path="${WOWAM_WOW_PATH}"
	local saved_key="${WOWAM_API_KEY}"

	mkdir -p -- "${XDG_CONFIG_HOME}/wowam"
	cat > "${XDG_CONFIG_HOME}/wowam/config.yaml" <<-CONFIG
	api_key: from-config
	wow_path: ${WOW_DIR}
	flavor: retail
	CONFIG

	unset WOWAM_WOW_PATH
	unset WOWAM_API_KEY

	run_wowam list
	check 'config supplies path and flavor' test "${LAST_STATUS}" -eq 0

	# A nested key under hosts.<host> beats the top level one, which is how
	# two machines with different layouts share one configuration file.  The
	# top level wow_path here is deliberately wrong.
	cat > "${XDG_CONFIG_HOME}/wowam/config.yaml" <<-CONFIG
	api_key: from-config
	wow_path: /nonexistent/global
	flavor: retail
	hosts:
	  local:
	    wow_path: ${WOW_DIR}
	CONFIG

	run_wowam list
	check 'a per-host wow_path wins over the global one' \
		test "${LAST_STATUS}" -eq 0

	# ...and the option still beats both.
	run_wowam --wow-path "${WOW_DIR}" list
	check 'the option still beats the config' test "${LAST_STATUS}" -eq 0

	# Without the per-host entry the wrong global path is used, so this must
	# fail rather than silently fall back to discovery.
	cat > "${XDG_CONFIG_HOME}/wowam/config.yaml" <<-CONFIG
	api_key: from-config
	wow_path: /nonexistent/global
	flavor: retail
	CONFIG

	run_wowam list
	check 'a wrong global path is not silently ignored' \
		test "${LAST_STATUS}" -ne 0

	rm -f -- "${XDG_CONFIG_HOME}/wowam/config.yaml"
	export WOWAM_WOW_PATH="${saved_path}"
	export WOWAM_API_KEY="${saved_key}"
}

# One column of the last piped table, body only, written to a file.  Rows are
# tab separated, so the untabbed summary lines around the table drop out.
table_column () {
	tail -n +2 "${SANDBOX}/last-output.txt" \
		| awk -F'\t' -v column="${1}" 'NF > 1 && $column != "" { print $column }' \
		> "${2}"
}

# Whether a file's lines are already in case insensitive order.  Compared in
# the ambient locale, which is the one wowam collated in.
is_sorted () {
	sort -f -- "${1}" > "${1}.sorted"
	cmp -s -- "${1}" "${1}.sorted"
}

# Every addon listing reads in name order, however the rows were produced.
test_tables_are_sorted () {
	run_wowam --flavor retail list
	check 'list exits zero' test "${LAST_STATUS}" -eq 0

	# Piped output is tab separated with a header, so the body's first
	# column is the addon name.
	table_column 1 "${SANDBOX}/list-names.txt"
	check 'list has rows to order' test -s "${SANDBOX}/list-names.txt"
	check 'list is sorted by addon name' is_sorted "${SANDBOX}/list-names.txt"

	run_wowam --flavor retail search boss
	check 'search exits zero' test "${LAST_STATUS}" -eq 0
	table_column 4 "${SANDBOX}/search-names.txt"
	check 'search is sorted by name' is_sorted "${SANDBOX}/search-names.txt"

	# fingerprint keeps the order of the paths it was given, because that is
	# the order the caller asked about, not a listing to browse.
	run_wowam fingerprint --addon "${RETAIL_ADDONS}/Details" \
		"${RETAIL_ADDONS}/HandRolledAddon"
	table_column 3 "${SANDBOX}/fingerprint-paths.txt"
	check 'fingerprint keeps argument order' \
		grep -q 'Details$' <(head -1 "${SANDBOX}/fingerprint-paths.txt")
}

# A host naming this machine is worked on directly: going out through ssh to
# reach our own filesystem needs a key and a listening sshd for no benefit.
test_local_hostname_is_not_remote () {
	local saved_path="${WOWAM_WOW_PATH}"
	local this_host

	this_host="$(hostname)"

	mkdir -p -- "${XDG_CONFIG_HOME}/wowam"
	cat > "${XDG_CONFIG_HOME}/wowam/config.yaml" <<-CONFIG
	flavor: retail
	host: ${this_host}
	hosts:
	  ${this_host}:
	    wow_path: ${WOW_DIR}
	CONFIG

	unset WOWAM_WOW_PATH

	# The ssh shim counts its invocations, so a run that touched ssh is
	# detectable.  Nothing here should.
	: > "${SANDBOX}/ssh-calls.txt"
	export WOWAM_TEST_SSH_LOG="${SANDBOX}/ssh-calls.txt"

	run_wowam list
	check 'a host naming this machine still works' test "${LAST_STATUS}" -eq 0
	check 'and does not go through ssh' test ! -s "${SANDBOX}/ssh-calls.txt"

	# The short name matches a fully qualified local hostname and vice versa.
	cat > "${XDG_CONFIG_HOME}/wowam/config.yaml" <<-CONFIG
	flavor: retail
	host: ${this_host%%.*}
	hosts:
	  ${this_host%%.*}:
	    wow_path: ${WOW_DIR}
	CONFIG

	run_wowam list
	check 'the short hostname matches too' test "${LAST_STATUS}" -eq 0

	# Its hosts.<name> block still applies, which is the point of keeping
	# the name as an alias: a wrong global path must not win.
	cat > "${XDG_CONFIG_HOME}/wowam/config.yaml" <<-CONFIG
	flavor: retail
	host: ${this_host}
	wow_path: /nonexistent/global
	hosts:
	  ${this_host}:
	    wow_path: ${WOW_DIR}
	CONFIG

	run_wowam list
	check 'the local host keeps its own config block' \
		test "${LAST_STATUS}" -eq 0

	rm -f -- "${XDG_CONFIG_HOME}/wowam/config.yaml"
	unset WOWAM_TEST_SSH_LOG
	export WOWAM_WOW_PATH="${saved_path}"
}

# Downloading several archives at once must produce exactly what downloading
# them one at a time produces; only the network stage overlaps.
test_parallel_downloads () {
	local sequential="${SANDBOX}/parallel-one"
	local concurrent="${SANDBOX}/parallel-many"
	local flavor

	for flavor in "${sequential}" "${concurrent}"; do
		mkdir -p -- "${flavor}/_retail_/Interface/AddOns"
		printf '!Flavor\nwow\n' > "${flavor}/_retail_/.flavor.info"
	done

	run_wowam --wow-path "${sequential}" --flavor retail --parallel 1 \
		install details questie deadly-boss-mods
	check 'sequential install exits zero' test "${LAST_STATUS}" -eq 0
	check 'sequential install says nothing about batching' \
		bash -c '! grep -qF "at a time" "'"${SANDBOX}/last-output.txt"'"'

	run_wowam --wow-path "${concurrent}" --flavor retail --parallel 3 \
		install details questie deadly-boss-mods
	check 'parallel install exits zero' test "${LAST_STATUS}" -eq 0
	check 'parallel install reports the batch' \
		file_contains "${SANDBOX}/last-output.txt" '3 at a time'

	check 'both installs produced the same folders' \
		bash -c 'diff <(ls -1 "'"${sequential}"'/_retail_/Interface/AddOns") \
		              <(ls -1 "'"${concurrent}"'/_retail_/Interface/AddOns")'

	# 0 means the same as 1, not "unlimited".
	run_wowam --wow-path "${concurrent}" --flavor retail --parallel 0 \
		update
	check 'parallel 0 is accepted' test "${LAST_STATUS}" -eq 0
	check 'parallel 0 does not batch' \
		bash -c '! grep -qF "at a time" "'"${SANDBOX}/last-output.txt"'"'

	# A single addon has nothing to overlap, so it must not announce a batch.
	run_wowam --wow-path "${sequential}" --flavor retail --parallel 4 \
		install evil-addon
	check 'one addon does not batch' \
		bash -c '! grep -qF "at a time" "'"${SANDBOX}/last-output.txt"'"'
}

# --------------------------------------------------------------------------
# Entry point
# --------------------------------------------------------------------------

main () {
	local -a suites=(
		test_help_and_license
		test_flavors
		test_search
		test_info
		test_dry_run_install
		test_install
		test_update
		test_flavor_isolation
		test_adopt
		test_fingerprint_helper
		test_remove
		test_backup
		test_restore
		test_restore_across_flavors
		test_sync
		test_auto_detection
		test_flavor_info_product
		test_forever_flavor
		test_ssh_flavors
		test_ssh_install
		test_ssh_update
		test_ssh_adopt
		test_ssh_remove
		test_ssh_state_isolation
		test_ssh_unreachable
		test_ssh_cleanup
		test_hostile_archive
		test_undistributable_file
		test_opted_out_addon
		test_missing_api_key
		test_rejected_api_key
		test_missing_wow_path
		test_config_file
		test_parallel_downloads
		test_tables_are_sorted
		test_local_hostname_is_not_remote
	)
	local suite

	trap cleanup EXIT INT TERM

	for suite in curl yq unzip python3
	do
		command -v "${suite}" >/dev/null 2>&1 || bail "missing ${suite}"
	done

	if [[ ! -x ${BUILD_DIR}/wowam ]]
	then
		bail "${BUILD_DIR}/wowam is missing; run make first"
	fi

	setup_sandbox
	start_mock

	printf 'TAP version 14\n'

	for suite in "${suites[@]}"
	do
		printf '# %s\n' "${suite}"
		"${suite}"
	done

	printf '1..%d\n' "${TESTS_RUN}"

	if [[ ${TESTS_FAILED} -gt 0 ]]
	then
		printf '# %d of %d assertions failed\n' "${TESTS_FAILED}" "${TESTS_RUN}" >&2
		return 1
	fi

	printf '# all %d assertions passed\n' "${TESTS_RUN}"
	return 0
}

main "${@}"
