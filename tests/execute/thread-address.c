#include <pthread.h>

_Thread_local int depth;
struct Counter {
    int field;
    int data[4];
};
_Thread_local struct Counter local;

struct Request {
    int (*worker)(int *, int *, int *);
    int *depth, *field, *element;
    int result;
};

static void *run(void *arg) {
    struct Request *r = arg;
    r->result = r->worker(r->depth, r->field, r->element);
    return 0;
}

int compare(int (*worker)(int *, int *, int *)) {
    struct Request request = {worker, &depth, &local.field, &local.data[2], -1};
    pthread_t thread;
    if (pthread_create(&thread, 0, run, &request))
        return 6;
    if (pthread_join(thread, 0))
        return 7;
    return request.result;
}
