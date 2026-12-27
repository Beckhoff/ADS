#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (C) 2021 - 2023 Beckhoff Automation GmbH & Co. KG
# Author: Patrick Bruenn <p.bruenn@beckhoff.com>

cleanup() {
	rm -f "${tmpfile-}"
}

as_hex() {
	if command -v tac > /dev/null; then
		local _tac_cmd='tac'
	else
		local _tac_cmd='tail -r'
	fi
	printf '0x'
	xxd -p -c1 "${1}" | ${_tac_cmd} | xxd -p -r | hexdump -v -e '/1 "%02X"'
}

check() {
	${ads_tool} "${netid}" "--gw=${remote}" "$@"
}

check_file() {
	local _test_string
	_test_string="$(date +%F%T)"
	readonly _test_string

	printf '%s\n' "${_test_string}" | check file write '%TC_INSTALLPATH%\test.txt'
	printf '%s\n' "${_test_string}" | check file write --append '%TC_INSTALLPATH%\test.txt'
	check file read '%TC_INSTALLPATH%\test.txt' > "${tmpfile}"
	printf '%s\n' "${_test_string}" "${_test_string}" | diff - "${tmpfile}"
	# Rename the file and verify the content moved along with it
	check file rename '%TC_INSTALLPATH%\test.txt' '%TC_INSTALLPATH%\test2.txt'
	check file read '%TC_INSTALLPATH%\test2.txt' > "${tmpfile}"
	printf '%s\n' "${_test_string}" "${_test_string}" | diff - "${tmpfile}"
	# Overwrite an existing destination and rename back to the original name
	printf 'overwrite me\n' | check file write '%TC_INSTALLPATH%\test.txt'
	# Without --overwrite the rename must fail when the destination exists
	if check file rename '%TC_INSTALLPATH%\test2.txt' '%TC_INSTALLPATH%\test.txt'; then
		printf 'check_file() rename succeeded without --overwrite!\n' >&2
		return 1
	fi
	check file rename --overwrite '%TC_INSTALLPATH%\test2.txt' '%TC_INSTALLPATH%\test.txt'
	check file delete '%TC_INSTALLPATH%\test.txt'
	local _exit_code=0
	check file read '%TC_INSTALLPATH%\test.txt' || _exit_code=$?
	# return code is truncated to one byte so 1804 == 0x70C becomes 0x0C == 12
	if ! test 12 -eq "${_exit_code}"; then
		printf 'check_file() delete mismatch:\n>%s<\n>%s<\n' "12" "${_exit_code}" >&2
		return 1
	fi
}

check_file_find() {
	# Prepare a well defined directory tree on the test-device
	check file write '/dev/shm/adslib-test/1/a'
	check file write '/dev/shm/adslib-test/1/aa'
	check file write '/dev/shm/adslib-test/1/2/b'
	check file write '/dev/shm/adslib-test/1/2/3/c'
	check file write '/dev/shm/adslib-test/1/2/3/4/d'

	# List a full directory hierarchy
	cat >"${tmpfile}" <<- 'EOF'
		/dev/shm/adslib-test
		/dev/shm/adslib-test/1
		/dev/shm/adslib-test/1/2
		/dev/shm/adslib-test/1/2/3
		/dev/shm/adslib-test/1/2/3/4
		/dev/shm/adslib-test/1/2/3/4/d
		/dev/shm/adslib-test/1/2/3/c
		/dev/shm/adslib-test/1/2/b
		/dev/shm/adslib-test/1/a
		/dev/shm/adslib-test/1/aa
	EOF
	check file find "/dev/shm/adslib-test" | LC_ALL=C sort | diff --text - "${tmpfile}"

	# Limit max depth
	cat >"${tmpfile}" <<- 'EOF'
		/dev/shm/adslib-test
		/dev/shm/adslib-test/1
		/dev/shm/adslib-test/1/2
		/dev/shm/adslib-test/1/a
		/dev/shm/adslib-test/1/aa
	EOF
	check file find --maxdepth=2 "/dev/shm/adslib-test" | LC_ALL=C sort | diff --text - "${tmpfile}"

	# Single file or directory exists
	# Limit max depth
	cat >"${tmpfile}" <<- 'EOF'
		/dev/shm/adslib-test/1
	EOF
	check file find --maxdepth=1 "/dev/shm/adslib-test/1"
	cat >"${tmpfile}" <<- 'EOF'
		/dev/shm/adslib-test/1/a
	EOF
	check file find --maxdepth=1 "/dev/shm/adslib-test/1/a"

	# Non existing file
	if check file find "/dev/shm/adslib-test/missing"; then
		printf 'check_file_find(): succeeded where it should not!\n' >&2
		return 1
	fi
}

check_registry () {
	local _regfile="${script_path}/test-data/simple.reg"

	# Parse a registry file and dump our parsed output and compare it with the original
	check registry verify < "${_regfile}" | tee check-registry-verify.log | diff --text - "${_regfile}"
}

expected_id_pairs() {
	cat <<-EOF
		devp-kvmblade01-docker-runner B1EA28BA-C1C1-33BB-F255-2AA53A470213 93
		devp-kvmblade02-docker-runner B4EAC02D-22BD-DEF8-BA0E-C837C77F6967 93
		devp-kvmblade03-docker-runner E84F01A1-3496-7BB5-E597-06500EA8114D 93
		devp-kvmblade04-docker-runner 29F5975D-AA71-757F-D24C-0F99E7D64079 93
		devp-kvmblade05-docker-runner 5D88FD40-76F8-AF0E-57CD-F10AF7F03437 93
		devp-kvmblade06-docker-runner DA5E3595-200F-1509-8988-DC00D0575C89 93
		devp-kvmblade07-docker-runner 7EA1BDFA-723D-5BBA-3079-C67A564C4AC3 93
		devp-kvmblade08-docker-runner 0CB95C14-29AD-B089-621B-27E9643C6165 93
		devp-kvmblade09-docker-runner 9BD136AA-52D1-36F4-4340-1C88584C7274 93
		devp-kvmblade10-docker-runner 5F5C3507-5082-1B68-7F80-C8E3771EDAEA 93
		kvm-build01 157B1659-6480-0B25-5F09-B377EA8CCCF2 94
		kvm-build02 59580D11-55AB-6CF7-C6AF-08C539FA3E59 93
		kvm-build03 A7A1FEB5-69A0-BFC2-534D-CAC4231742AE 93
		kvm-build04 F9728AC4-6F99-614E-6797-ED7154EA80E2 94
		kvm-build05 FC80896E-8842-E64C-ECE0-A87C3EF9026D 94
		kvm-build06 7DDC979F-5788-9BA0-E722-444050D55DE9 93
		kvm-build07 BB8DC8C1-110A-B034-AC62-01032457A22F 94
		kvm-build08 DEAF1263-7C30-6D2F-8760-4C2690EF888F 94
		kvm-build09 7623C857-91A3-9963-19C5-CDB618E3ADDF 93
	EOF
}

check_license() {
	local _platformid
	if ! _platformid="$(check license platformid)"; then
		printf 'check_license() reading platformid failed\n' >&2
		return 1
	fi

	local _systemid
	if ! _systemid="$(check license systemid)"; then
		printf 'check_license() reading systemid failed\n' >&2
		return 1
	fi

	local _pair="${_systemid} ${_platformid}"
	if ! expected_id_pairs | grep --quiet "${_pair}"; then
		printf 'check_license() id mismatch:\n>%s<\nExpected one of these:\n' "${_pair}" >&2
		expected_id_pairs >&2
		return 1
	fi
}

check_loglevel() {
	local _hidden
	_hidden="$(${ads_tool} [] --log-level=4 netid 2>&1 | tee "${tmpfile}" | wc -l)"
	if test "${_hidden}" -gt 0; then
		printf 'check_loglevel(): failed.\n--log-level=4 should have disable all messages, but we saw:\n' >&2
		cat "${tmpfile}"
		return 1
	fi

	local _default
	_default="$(${ads_tool} [] netid 2>&1 | wc -l)"
	if ! test "${_default}" -gt 0; then
		printf 'check_loglevel() failed.\nBy default we should see an error message for our broken hostname\n' >&2
		return 1
	fi
}

check_pciscan() {
	check pciscan 0x15EC5000
}


check_plc_variable() {
	local _var="${1}"
	local _value="${2}"

	# Try to read a generic variable
	check plc read-symbol "${_var}" | tee "${tmpfile}.backup"

	# Overwrite a generic variable and verify the value was changed
	check plc write-symbol "${_var}" "${_value}"
	check plc read-symbol "${_var}" | diff - "${tmpfile}"

	# Now, restore the old value of the variable and verify the value
	# is back to original.
	check plc write-symbol "${_var}" "$(cat "${tmpfile}.backup")"
	check plc read-symbol "${_var}" | diff - "${tmpfile}.backup"
}

check_plc() {
	# Basic JSON output is working
	check plc show-symbols

	# Try generic access to integer variables
	printf '2147483647\n' > "${tmpfile}"
	check_plc_variable MAIN.nTestCasesFailed 2147483647
	check_plc_variable MAIN.nTestCasesFailed '0x7FFFFFFF'

	# BOOL and byte are more special cases we should verify
	printf '1\n' > "${tmpfile}"
	check_plc_variable MAIN.bInitTest 1
	printf '10\n' > "${tmpfile}"
	check_plc_variable MAIN.moreBytes 10

	# sLogPath is a T_MaxString, which is a 255 byte character array with one
	# additional byte for the zero terminator. So we expect 254 padding bytes
	# behind our string, when we read it back.
	{
		printf '10'
		dd if=/dev/zero bs=1 count=254
	} > "${tmpfile}"
	check_plc_variable MAIN.sLogPath '10'
}

check_raw() {
	local _test_string
	_test_string="$(date +%F%T)"
	readonly _test_string

	# ADSIGRP_SYM_VERSION returns one byte even when the buffer is larger.
	check raw --read=4 0xF008 0 </dev/null > "${tmpfile}"
	local _size
	_size="$(wc -c < "${tmpfile}")"
	if ! test 1 -eq "${_size}"; then
		printf 'Expected a one-byte symbol version, got %s bytes\n' "${_size}" >&2
		return 1
	fi

	# get symbol handle from PLC, written as binary to file
	printf 'MAIN.moreBytes' | check raw --read=4 0xF003 0 > "${tmpfile}"

	# use symbol handle from binary as index offset to write to variable by handle
	printf '%s' "${_test_string}" | check raw 0xF005 "$(as_hex "${tmpfile}")"

	# read back the written timestamp 0xF005 == 61445
	local _response
	_response="$(check raw --read=255 61445 "$(as_hex "${tmpfile}")")"
	if ! test "${_test_string}" = "${_response}"; then
		printf 'check_raw() mismatch:\n>%s<\n>%s<\n' "${_test_string}" "${_response}" >&2
		return 1
	fi
}

rtime_max_latency() {
	local _latencies=

	if ! _latencies="$(check rtime read-latency)"; then
		return 1
	fi
	printf '%s' "${_latencies}" | awk '{print $3}' | sort | tail -n1 | wc -l
}

check_rtime() {
	local _old_latency
	local _new_latency

	_old_latency="$(rtime_max_latency)"
	_new_latency="$(rtime_max_latency)"
	if ! test "${_old_latency}" -le "${_new_latency}"; then
		printf 'check_rtime() latency mismatch:\n%s > %s\n' "${_old_latency}" "${_new_latency}" >&2
		return 1
	fi
}

check_startprocess() {
	local _result="result$(date +%s).sh"
	local _dir='/root'

	# Check that result cannot be executed yet (nonexistent)
	if check startprocess "${_dir}/${_result}"; then
		printf 'check_startprocess(): succeeded where it should not!\n' >&2
		return 1
	fi

	# Now, we use startprocess to create an empty executable on the target
	# device. We have to use /usr/bin/env, because the used tools have different
	# pathes on Debian and FreeBSD. Additionally, we wait a second after each
	# command, because ADS will return immediately after the process was started,
	# but we have no easy possibility to find out when it is finished. Yeah, we
	# could run a loop in /bin/sh but doing that correctly with a timeout limit
	# is not trivial and overkill, if sleep 1 is sufficient for our test!
	if ! check startprocess "--directory=${_dir}" /usr/bin/env "touch '${_result}'"; then
		printf 'check_startprocess(): failed to create empty file!\n' >&2
		return 1
	fi

	# Increase the chance that we lose the race against "touch" running on the target
	sleep 1
	if ! check startprocess --hidden /usr/bin/env "chmod +x '${_dir}/${_result}'"; then
		printf 'check_startprocess(): failed to make file executable!\n' >&2
		return 1
	fi

	# Increase the chance that we lose the race against "chmod" running on the target
	sleep 1
	# Check that we can now execute the result
	if ! check startprocess "${_dir}/${_result}"; then
		printf 'check_startprocess(): failed to run test file!\n' >&2
		return 1
	fi
}

check_state() {
	if ! check state; then
		printf 'check_state() could not read anything\n' >&2
		return 1
	fi

	# The same value twice must not turn into a single write.
	if check state "${ADSSTATE_RUN}" "${ADSSTATE_RUN}"; then
		printf 'state accepted two values without --compare\n' >&2
		return 1
	fi
	if check state --compare CONFIG RUN STOP; then
		printf 'state --compare accepted three values\n' >&2
		return 1
	fi

	# This might disconnect our ADS connection, so we ignore that expected error
	check state "${ADSSTATE_RESET}" || true

	# Now, wait until TwinCAT reaches RUN
	check "--retry=${BHF_CI_ADS_RETRY_LIMIT}" state --compare RUN
	check state --compare CONFIG RUN

	# And wait until the PLC is ready, too
	${ads_tool} "${netid}:851" "--gw=${remote}" "--retry=${BHF_CI_ADS_RETRY_LIMIT}" state --compare 5
}

check_sysserv() {
	# The ads-server registry sets CONFIG for the next boot.
	local _startup_state
	if ! _startup_state="$(check sysserv startup-state)"; then
		printf 'check_sysserv(): read startup state failed\n' >&2
		return 1
	fi
	if ! test "${_startup_state}" = '15'; then
		printf 'check_sysserv(): startup state is "%s", expected CONFIG (15).\n' "${_startup_state}" >&2
		return 1
	fi

	# reconfig waits until the target restarted into CONFIG, so a direct
	# compare without retry must already report CONFIG.
	check sysserv reconfig
	check state --compare 15

	# Reconfig is repeatable, so trigger it again and verify CONFIG again.
	check sysserv reconfig
	check state --compare 15

	# Now, we can reset the target and verify that it is back in RUN.
	check state "${ADSSTATE_RESET}" || true
	check "--retry=${BHF_CI_ADS_RETRY_LIMIT}" state --compare 5
}

check_var() {
	local _response

	if ! check var --type=BOOL 'MAIN.bInitTest' '1'; then
		printf 'check_var() BOOL write 1 failed\n' >&2
		return 1
	fi
	_response="$(check var --type=BOOL 'MAIN.bInitTest')"
	if ! test "${_response}" = '1'; then
		printf 'check_var() BOOL mismatch:\n>%s<\n>%s<\n' "1" "${_response}" >&2
		return 1
	fi

	if ! check var --type=BOOL 'MAIN.bInitTest' '0'; then
		printf 'check_var() BOOL write 0 failed\n' >&2
		return 1
	fi
	_response="$(check var --type=BOOL 'MAIN.bInitTest')"
	if ! test "${_response}" = '0'; then
		printf 'check_var() BOOL mismatch:\n>%s<\n>%s<\n' "0" "${_response}" >&2
		return 1
	fi

	if ! check var --type=DWORD 'MAIN.nTestCasesFailed' '10'; then
		printf 'check_var() DWORD write 10 failed\n' >&2
		return 1
	fi
	_response="$( check var --type=DWORD 'MAIN.nTestCasesFailed')"
	if ! test "${_response}" = '10'; then
		printf 'check_var() DWORD mismatch:\n>%s<\n>%s<\n' "10" "${_response}" >&2
		return 1
	fi

	local _test_string
	_test_string="$(date +%F%T)"
	readonly _test_string
	if ! check var --type=STRING 'MAIN.sLogPath' "${_test_string}"; then
		printf 'check_var() string write >%s< failed\n' "${_test_string}" >&2
		return 1
	fi
	_response="$(check var --type=STRING 'MAIN.sLogPath')"
	if ! test "${_test_string}" = "${_response}"; then
		printf 'check_var() string mismatch:\n>%s<\n>%s<\n' "${_test_string}" "${_response}" >&2
		return 1
	fi
}

check_version() {
	local _debian_version
	local _our_version

	_our_version="$(${ads_tool} --version)"
	_debian_version="$(awk '{print $2; exit}' "${script_path}/../debian/changelog")"
	if ! test "(${_our_version})" = "${_debian_version}"; then
		printf 'ERROR version missmatch between tool(%s) and debian package(%s)\n' \
			"${_our_version}" "${_debian_version}"
		return 1
	fi
}

set -e
set -u

readonly BHF_CI_ADS_RETRY_LIMIT="${BHF_CI_ADS_RETRY_LIMIT-10}"
readonly ADSSTATE_RESET=2
readonly ADSSTATE_RUN=5

readonly script_path="$(cd "$(dirname "${0}")" && pwd)"
readonly remote="${1-ads-server}"
readonly ads_tool="${QEMU_USER_EMULATION-} ${2-${script_path}/../build/adstool}"

netid="$(${ads_tool} "${remote}" netid)"
readonly netid

trap cleanup EXIT INT TERM
tmpfile="$(mktemp)"
readonly tmpfile

# --log-level requires no PLC
check_loglevel

# always check state first to have the PLC in RUN!
check_state

check_file
check_file_find
check_registry
check_license
check_pciscan
check_plc
check_raw
check_rtime
check_startprocess
check_sysserv
check_var
check_version
