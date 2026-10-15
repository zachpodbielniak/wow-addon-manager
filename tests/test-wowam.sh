#!/usr/bin/env bash
#
# test-wowam.sh - integration test for the wowam command line tool.
#
# Copyright (C) 2026 Zach Podbielniak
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

	mkdir -p -- "${RETAIL_ADDONS}" "${ERA_ADDONS}" "${SANDBOX}/bin"
	printf '!Flavor\nwow\n' > "${WOW_DIR}/_retail_/.flavor.info"
	printf '!Flavor\nwow_classic_era\n' > "${WOW_DIR}/_classic_era_/.flavor.info"

	# A directory wowam must ignore rather than guess at.
	mkdir -p -- "${WOW_DIR}/_madeup_/Interface/AddOns"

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
	export WOWAM_API_KEY='test-key'
	export WOWAM_WOW_PATH="${WOW_DIR}"
	export PATH="${SANDBOX}/bin:${REPO_ROOT}/bin:${REPO_ROOT}/build:${PATH}"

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
}

# Runs wowam, capturing stdout and stderr together, and reports its status in
# ${LAST_STATUS} and its output in ${LAST_OUTPUT}.
run_wowam () {
	LAST_STATUS=0
	LAST_OUTPUT="$(wowam "${@}" 2>&1)" || LAST_STATUS=$?
	printf '%s\n' "${LAST_OUTPUT}" > "${SANDBOX}/last-output.txt"
}

state_file () {
	printf '%s\n' "${XDG_STATE_HOME}/wowam/${1}.yaml"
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

	run_wowam --flavor retail adopt
	check 'second adopt finds nothing new' file_contains "${SANDBOX}/last-output.txt" 'already managed'
}

test_fingerprint_helper () {
	# The fingerprint wowam computes locally must equal the one the mock
	# server derived from an independent MurmurHash2 implementation, which is
	# what made the adopt test above match.
	run_wowam fingerprint "${RETAIL_ADDONS}/Details/Details.toc"
	check 'fingerprint exits zero' test "${LAST_STATUS}" -eq 0

	local printed
	local expected

	printed="$(wowam-murmur2 --quiet "${RETAIL_ADDONS}/Details/Details.toc")"
	expected="$(python3 -c '
import sys
sys.path.insert(0, sys.argv[1])
import importlib.util
spec = importlib.util.spec_from_file_location("mock", sys.argv[2])
mock = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mock)
print(mock.fingerprint(open(sys.argv[3], "rb").read()))
' "${REPO_ROOT}/tests" "${REPO_ROOT}/tests/mock-curseforge.py" "${RETAIL_ADDONS}/Details/Details.toc")"

	check 'C and Python fingerprints agree' test "${printed}" = "${expected}"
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
	check 'no partial folder was left behind' dir_missing "${RETAIL_ADDONS}/NoDownload"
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

	rm -f -- "${XDG_CONFIG_HOME}/wowam/config.yaml"
	export WOWAM_WOW_PATH="${saved_path}"
	export WOWAM_API_KEY="${saved_key}"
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
		test_hostile_archive
		test_undistributable_file
		test_missing_api_key
		test_rejected_api_key
		test_missing_wow_path
		test_config_file
	)
	local suite

	trap cleanup EXIT INT TERM

	for suite in curl yq unzip python3
	do
		command -v "${suite}" >/dev/null 2>&1 || bail "missing ${suite}"
	done

	if [[ ! -x ${REPO_ROOT}/build/wowam-murmur2 ]]
	then
		bail 'build/wowam-murmur2 is missing; run make first'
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
