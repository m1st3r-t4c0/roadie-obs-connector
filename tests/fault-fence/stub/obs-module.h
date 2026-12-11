#pragma once
// Stand-in for libobs in tests/fault-fence: the fence only reads OBS's version for its report.
extern "C" const char *obs_get_version_string(void);
