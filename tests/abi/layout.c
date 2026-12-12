#include <stdbool.h>
#include <string.h>

#pragma pack(push, 1)
struct Record {
    unsigned mode : 3;
    bool ready : 1;
    unsigned : 4;
    signed count : 6;
    long amount;
};
#pragma pack(pop)

long check_record(const void *p, long size, long alignment) {
    struct Record r;
    if (size != sizeof(r) || alignment != _Alignof(struct Record))
        return 0;
    memcpy(&r, p, sizeof(r));
    return r.mode == 5 && r.ready && r.count == -18 && r.amount == 1234;
}
