// Standalone correctness test and optional CPU microbenchmark. No portal or live capture.
#include "../blooddrive_portal.c"
#include <assert.h>
#include <time.h>

static void reference_compose(uint8_t *dst, size_t canvas_width, int64_t width, int64_t height,
                                 int64_t dx, int64_t dy, uint32_t frame_width, uint32_t frame_height,
                                 const uint8_t *frame, int64_t got, size_t canvas_need) {
    for (uint32_t y = 0; y < frame_height; y++) {
        int64_t cy = dy + (int64_t)y;
        if (cy < 0 || cy >= height) continue;
        for (uint32_t x = 0; x < frame_width; x++) {
            int64_t cx = dx + (int64_t)x;
            if (cx < 0 || cx >= width) continue;
            size_t src_i = ((size_t)y * frame_width + x) * 4;
            size_t dst_i = ((size_t)cy * canvas_width + (size_t)cx) * 4;
            if (src_i + 3 < (size_t)got && dst_i + 3 < canvas_need) {
                dst[dst_i] = frame[src_i];
                dst[dst_i + 1] = frame[src_i + 1];
                dst[dst_i + 2] = frame[src_i + 2];
                dst[dst_i + 3] = frame[src_i + 3];
            }
        }
    }
}


static uint32_t seed = 75431;
static uint32_t sample(void) { seed = 1664525u * seed + 1013904223u; return seed; }

static void compare(void) {
    enum { CAP = 4 * 48 * 48 };
    uint8_t src[CAP], dst[CAP], ref[CAP];
    for (size_t i=0; i<CAP; ++i) src[i] = (uint8_t)(sample() >> 20);
    for (int i=0; i<20000; ++i) {
        int w = 1 + sample()%40, h = 1 + sample()%40;
        int fw = 1 + sample()%43, fh = 1 + sample()%43;
        int x = (int)(sample()%87) - 43, y = (int)(sample()%87) - 43;
        size_t stride = w + sample()%8;
        int64_t got = (i%3) ? fw*fh*4 : (int64_t)(sample() % (fw*fh*4));
        size_t cap = (i%5) ? stride*h*4 : sample()%(stride*h*4);
        memset(dst,0x5a,CAP); memset(ref,0x5a,CAP);
        reference_compose(ref,stride,w,h,x,y,fw,fh,src,got,cap);
        portal_compose_frame(dst,stride,w,h,x,y,fw,fh,src,got,cap);
        assert(memcmp(dst,ref,CAP)==0);
    }
    portal_compose_frame(dst,32,32,32,0,0,32,32,src,-1,CAP);
    assert(memcmp(dst,ref,CAP)==0);
    puts("20000 clipped RGBA comparisons passed, invalid read ignored");
}

static void test_batch_scope(void) {
    assert(blooddrive_portal_batch_scope(1)==0 && !bd_region_batch_enabled);
    assert(blooddrive_portal_batch_scope(3)==0 && bd_region_batch_enabled);
    bd_region_cache_order[0]=1;
    bd_region_cache_count=2;
    bd_region_cache_mask=3;
    bd_region_cache_frames[1]=malloc(16);
    assert(bd_region_cache_frames[1] && portal_region_cache_expected(1));
    assert(!portal_region_cache_expected(0));
    blooddrive_portal_batch_scope(3);  // new observation, same monitor order
    assert(!portal_region_cache_expected(1) && !bd_region_cache_frames[1]);
    blooddrive_portal_batch_scope(0);
    assert(!bd_region_batch_enabled && !bd_region_cache_mask);
}

static int compare_double(const void *a, const void *b) {
    double x=*(const double*)a, y=*(const double*)b;
    return (x>y)-(x<y);
}
static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec * 1e-6;
}
static void benchmark(void) {
    // Three synthetic tiles in a 7680x2920 canvas. Times exclude capture and PNG.
    enum { W=7680,H=2920,N=31 };
    const int tiles[3][4]={{0,0,1920,1080},{1920,0,3840,2160},{5760,0,1440,2560}};
    const size_t bytes=(size_t)W*H*4;
    uint8_t *src=malloc(bytes), *out[2]={calloc(1,bytes),calloc(1,bytes)};
    assert(src && out[0] && out[1]);
    for (size_t i=0; i<bytes; ++i) src[i]=(uint8_t)(sample()>>16);
    double times[2][N];
    for (int round=0; round<N+3; ++round) {
        for (int j=0; j<2; ++j) {
            int k=(round+j)%2;
            double start=now_ms();
            for (int i=0; i<3; ++i) {
                const int *t=tiles[i];
                (k ? portal_compose_frame : reference_compose)(out[k],W,W,H,t[0],t[1],t[2],t[3],src,(int64_t)t[2]*t[3]*4,bytes);
            }
            double elapsed=now_ms()-start;
            if (round>=3) times[k][round-3]=elapsed;
        }
    }
    assert(memcmp(out[0],out[1],bytes)==0);
    for (int k=0; k<2; ++k) {
        qsort(times[k],N,sizeof(double),compare_double);
        printf("%s median %.3f ms p95 %.3f ms\n", k?"rows":"reference",times[k][N/2],times[k][29]);
        free(out[k]);
    }
    free(src);
}
int main(int argc,char **argv) {
    compare();
    test_batch_scope();
    if (argc>1 && !strcmp(argv[1],"--bench")) benchmark();
    return 0;
}
