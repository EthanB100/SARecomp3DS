/* The update check's TEST key: the public half of a throw-away Ed25519 pair made for the host tests, the fixtures in
 * tests/update/ and the local test server (tools/test/update_server.py). Its private half never enters the
 * repository (build/update-test-key/test.pem, git-ignored; tools/packaging/update_manifest.py --test-fixtures makes a
 * new pair there when it is missing, and then the fixtures and this line change together).
 *
 * It signs only the channel "test", which a release app refuses (update_core.c), and it is compiled only into
 * tests/ and into CIAs made with build_cia.sh --test-build. Never into a release app. */
#pragma once

#define UPD_TEST_KEY "21c17bb363890945400cc0bf42960818fa362bf0631d0b24d1051c1866e34dce"
#define UPD_TEST_KEY_NONE "0000000000000000000000000000000000000000000000000000000000000000"
