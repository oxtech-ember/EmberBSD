# $NetBSD$
#
# Copyright (c) 2026 The aiBSD contributors.
# SPDX-License-Identifier: BSD-2-Clause

atf_test_case changepri cleanup
changepri_head() {
	atf_set "descr" "A change of priority does not undo a migration"
	atf_set "require.user" "root"
	atf_set "require.progs" "modload modunload sysctl"
	atf_set "timeout" "300"
}
changepri_body() {
	if [ "$(sysctl -n hw.ncpuonline)" -lt 2 ]; then
		atf_skip "needs two online CPUs"
	fi
	if ! modload "$(atf_get_srcdir)/affinity_tester/affinity_tester.kmod"; then
		if [ "$(sysctl -n kern.securelevel)" -gt 0 ]; then
			atf_skip "securelevel forbids loading the test module"
		fi
		atf_fail "cannot load affinity_tester.kmod"
	fi
	if ! sysctl -q -w kern.affinity_tester.run=changepri; then
		atf_fail "$(sysctl -n kern.affinity_tester.result)"
	fi
}
changepri_cleanup() {
	modunload affinity_tester >/dev/null 2>&1 || true
}

atf_init_test_cases() {
	atf_add_test_case changepri
}
