// Default compatibility settings
#ifndef NOTPROTON_FEATS_DEFAULTS_H
#define NOTPROTON_FEATS_DEFAULTS_H

#include <stddef.h>
#include <stdint.h>

#define NP_DEFAULTS_ROSETTA 0
#define NP_DEFAULTS_FEX     1

#define NP_DEFAULTS_TEXT_MAX   1024

int np_defaults_save(uint32_t runner, const char *text);

int np_defaults_save_build(const char *build, uint32_t runner, const char *text);

// Returns -1 if the defaults saved but some CrossOver versions kept their own settings.
int np_defaults_apply_build(const char *build, uint32_t runner);

// Returns 0 if the file is there but can't be read.
int np_defaults_read(uint32_t runner, char *out, size_t size);

// Returns 0 if the version has no settings of its own, -1 if they can't be read.
int np_defaults_read_build(const char *build, uint32_t runner, char *out, size_t size);

// One "windows NOTPROTON_X" or "macos NOTPROTON_X" per line.
#define NP_PLUGIN_DEFAULTS_FILE    "plugin-defaults"
#define NP_PLUGIN_DEFAULTS_MAX     (64 * 1024)
#define NP_PLUGIN_DEFAULT_WINDOWS  1u
#define NP_PLUGIN_DEFAULT_MACOS    2u

// Which of NP_PLUGIN_DEFAULT_WINDOWS and NP_PLUGIN_DEFAULT_MACOS the saved text turns the row on for.
unsigned np_defaults_plugin_bits(const char *text, size_t len, const char *id, size_t id_len);

int np_defaults_save_plugin(const char *id, unsigned on);

#endif // NOTPROTON_FEATS_DEFAULTS_H
