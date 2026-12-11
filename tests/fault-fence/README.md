# Fault fence probe

Qt only, no OBS (roadie `docs/specs/obs-plugin.md` §25.3). Builds `src/fault-fence.cpp` into a test
program, with stand-ins for the connector's mode and OBS's version, and checks:

- a fault in the fenced code's own module is caught, the connector goes Off, and the report reads
  like an OBS crash report (exception, fault address, a `(Crashed)` thread naming the module);
- once Off, a fenced call does not run;
- a fault inside another DLL (the C runtime here, standing in for OBS or Qt) is **not** caught: a
  child process runs it and must end with `c0000005`, which is what OBS's crash handler would see.

Configure with the same `CMAKE_PREFIX_PATH` as the plugin, build Release, and run
`fault-fence-probe.exe` with Qt's `bin` first in PATH. Exit 0 is a pass.
