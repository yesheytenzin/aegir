#ifndef AEGIR_COMMON_DIAG_H
#define AEGIR_COMMON_DIAG_H

#include <stdbool.h>
#include <stddef.h>

#include "common/util.h"

typedef enum DiagCode {
    DIAG_NONE = 0,
    E0000,
    E0101, E0102, E0103, E0104, E0105, E0106, E0107,
    E0201, E0202, E0203, E0204, E0205,
    E0301, E0302, E0303, E0304, E0305, E0306, E0307, E0308, E0309,
    E0310, E0311, E0312, E0313, E0314, E0315, E0316, E0317, E0318,
    E0319,
    E0320, E0321, E0322, E0323, E0324, E0325, E0326, E0327, E0328, E0329,
    E0401, E0402, E0403, E0404, E0405, E0406, E0407, E0408, E0409, E0410, E0411,
    E0330, E0331, E0332, E0333,
    E0340, E0341, E0342, E0343, E0344, E0345, E0346, E0347,
    E0348, E0349, E0350, E0351, E0352, E0353, E0354, E0355, E0356, E0357, E0358, E0359, E0360, E0361, E0362, E0363, E0364, E0365, E0366, E0367, E0368, E0369, E0370, E0371, E0372, E0373,
    E0419, E0420, E0421, E0422, E0423, E0424,
    E0439, E0440, E0441
} DiagCode;

typedef struct Diag {
    DiagCode code;
    size_t offset;      /* byte offset of the reported span start */
    char detail[256];   /* optional copied detail text (empty = none) */
} Diag;

const char *diag_code_str(DiagCode code);
const char *diag_base_message(DiagCode code);

/* Color mode: 0 auto (TTY and NO_COLOR unset), 1 always, 2 never. */
void diag_set_color_mode(int mode);
bool diag_color_enabled(int fd);

void diag_clear(Diag *diag);
/* Set a diagnostic; ignored if one is already set. detail may be NULL. */
bool diag_set(Diag *diag, DiagCode code, size_t offset, const char *detail);

struct SourceFile;

/* Render the exact three-line compile diagnostic to stderr. */
void diag_render(const char *path, const struct SourceFile *src, const Diag *diag);

/* Optional compiler context included in E0000 reports (version/command/input). */
void diag_set_context(const char *version, int argc, char **argv);
void diag_set_input_path(const char *path);

/* Internal E0000 rendering. */
void internal_error_report(const char *detail);
AEGIR_NORETURN void internal_error_fatal(const char *detail);

#endif

/* Versioned machine-readable diagnostic output (schema_version 1) written to
 * stdout. diag == NULL emits an empty diagnostics array. */
void diag_render_json(const char *path, const struct SourceFile *src,
                      const Diag *diag);
