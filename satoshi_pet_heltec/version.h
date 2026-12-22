#ifndef VERSION_H
#define VERSION_H

// This firmware's version. Raise it for every release (tools/ota/publish.py
// reads it from here): a pet only installs a release with a higher code.
// Code = major*10000 + minor*100 + patch (each 0-99), so 0.2.0 -> 200.
#define FIRMWARE_VERSION "0.1.14"
#define FIRMWARE_VERSION_CODE 114

#endif
