#include <stddef.h>

typedef size_t (*Op)(const char *, size_t);
static Op saved;
void save(Op fn) {
    saved = fn;
}
Op get(void) {
    return saved;
}
size_t apply(const char *s) {
    return saved(s, 5);
}
size_t exported_size(const char *, size_t);
size_t from_export(const char *s) {
    return exported_size(s, 5);
}
