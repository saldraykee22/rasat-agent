# Building and verification

[← Back to README](../README.md)

Requirements on the build machine (the output is a 32-bit Windows executable):

- MinGW-w64 i686, win32 threads, MSVCRT, GCC 16.2.0 (niXman mingw-builds
  `i686-16.2.0-release-win32-dwarf-msvcrt-rt_v14-rev1`)
- Bash

The build is developed and tested on Windows with that toolchain. A Linux host with
the same cross-compiler should work as well, but is not what the project tests.

```bash
export PATH="/c/projeler/toolchains/mingw32/bin:$PATH"   # adjust
bash tools/build.sh
```

This produces `build/rasat.exe` and runs the mandatory import audit
(`tools/audit_imports.sh`): the PE subsystem must be 5.0/5.1 and no Vista+ API may be
imported. The audit fails closed.

`RASAT_TEST_HOOKS=1 bash tools/build.sh` additionally builds `build/rasat-test.exe`
with test hooks enabled.

Offline tests:

```bash
bash tests/run_all.sh
```

This compiles and runs 32 test binaries (plus the version check) covering network,
SSE, tools, approval, memory, home resolution, skills, sessions, redaction, pruning,
retry, YAML and CA handling. No network access and no API key are needed.

The bundled-skills copy step and the release package are checked separately with
`bash tools/release.sh`, which also writes `dist/SHA256SUMS.txt`.

The CI-style checks do not prove that the binary starts on XP; that is verified in
Windows XP SP3 and Windows 2000 SP4 virtual machines before each release.

