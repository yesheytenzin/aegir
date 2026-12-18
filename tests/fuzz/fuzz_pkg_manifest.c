#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tools/pkg.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char tmpl[] = "/tmp/aegir-fuzz-manifest-XXXXXX";
    char path[256];
    char *dir;
    FILE *f;
    if (size > 1024u * 1024u + 32u) {
        return 0;
    }
    dir = mkdtemp(tmpl);
    if (dir == NULL) {
        return 0;
    }
    snprintf(path, sizeof(path), "%s/lang.toml", dir);
    f = fopen(path, "wb");
    if (f != NULL) {
        if (size > 0) {
            (void)fwrite(data, 1, size, f);
        }
        (void)fclose(f);
        (void)pkg_manifest_check_path(dir);
    }
    (void)unlink(path);
    (void)rmdir(dir);
    return 0;
}
