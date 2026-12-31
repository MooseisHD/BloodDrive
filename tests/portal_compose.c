// Standalone correctness test and optional CPU microbenchmark. No portal or live capture.
#include "../blooddrive_portal.c"
#include <assert.h>
#include <limits.h>
#include <sys/socket.h>
#include <sys/stat.h>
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
static char test_executable[PATH_MAX];

// Save the real test binary before replacing PATH with the fake gst directory.
// realpath() also handles relative argv[0] values without allocating memory;
// the PATH search covers invocation by executable name alone.
static int save_test_executable(const char *argv0) {
    char resolved[PATH_MAX];
    if (argv0 == NULL || argv0[0] == '\0') return -1;
    if (realpath(argv0, resolved) != NULL) goto found;
    if (strchr(argv0, '/') == NULL) {
        const char *path = getenv("PATH");
        const char *cursor = path != NULL ? path : "";
        while (*cursor != '\0') {
            const char *colon = strchr(cursor, ':');
            size_t dir_len = colon != NULL ? (size_t)(colon - cursor) : strlen(cursor);
            if (dir_len > 0 && dir_len < PATH_MAX) {
                char candidate[PATH_MAX];
                int n = snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)dir_len, cursor, argv0);
                if (n > 0 && (size_t)n < sizeof(candidate) && access(candidate, X_OK) == 0 &&
                    realpath(candidate, resolved) != NULL) goto found;
            }
            if (colon == NULL) break;
            cursor = colon + 1;
        }
    }
    return -1;

found:
    if (snprintf(test_executable, sizeof(test_executable), "%s", resolved) >= (int)sizeof(test_executable))
        return -1;
    return 0;
}

static int write_all(int fd, const uint8_t *bytes, size_t count) {
    size_t done = 0;
    while (done < count) {
        ssize_t n = write(fd, bytes + done, count - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static int read_all(int fd, uint8_t *bytes, size_t count) {
    size_t done = 0;
    while (done < count) {
        ssize_t n = read(fd, bytes + done, count - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

// The test executable is symlinked as gst-launch-1.0. posix_spawnp therefore
// exercises the production spawn path while this mode supplies deterministic
// PipeWire input and RGBA output without starting GStreamer itself.
static int fake_gst_main(int argc, char **argv) {
    const char *dir = getenv("BD_PORTAL_TEST_DIR");
    const char *source = NULL;
    const char *caps = NULL;
    assert(dir != NULL);
    for (int i = 1; i < argc; ++i) {
        if (!strncmp(argv[i], "target-object=", 14) || !strncmp(argv[i], "path=", 5)) source = argv[i];
        if (!strncmp(argv[i], "video/x-raw,format=RGBA,", 24)) caps = argv[i];
    }
    assert(source != NULL && caps != NULL);
    char log_path[PATH_MAX];
    assert(snprintf(log_path, sizeof(log_path), "%s/%s.args", dir, source) > 0);
    int log = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(log >= 0);
    for (int i = 1; i < argc; ++i) assert(dprintf(log, "%s\n", argv[i]) > 0);
    assert(close(log) == 0);

    uint32_t width = 0, height = 0;
    assert(sscanf(caps, "video/x-raw,format=RGBA,width=%u,height=%u", &width, &height) == 2);
    uint8_t marker = 0;
    assert(read_all(0, &marker, 1) == 0); // authorized remote arrives as fd=0
    size_t need = (size_t)width * height * 4u;
    uint8_t *frame = malloc(need);
    assert(frame != NULL);
    for (size_t i = 0; i < need; ++i) frame[i] = (uint8_t)(marker + i * 13u);
    assert(write_all(1, frame, need) == 0); // fdsink arrives as fd=1
    free(frame);
    return 0;
}

static void read_args(const char *dir, const char *source, char *out, size_t cap) {
    char path[PATH_MAX];
    assert(snprintf(path, sizeof(path), "%s/%s.args", dir, source) > 0);
    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    struct stat st;
    assert(fstat(fd, &st) == 0);
    assert(st.st_size > 0 && (size_t)st.st_size < cap);
    assert(read_all(fd, (uint8_t *)out, (size_t)st.st_size) == 0);
    out[st.st_size] = '\0';
    assert(close(fd) == 0);
}

static void assert_pipeline_args(const char *args, const char *source, const char *caps) {
    assert(strstr(args, "pipewiresrc\n") != NULL);
    assert(strstr(args, "fd=0\n") != NULL);
    assert(strstr(args, source) != NULL);
    assert(strstr(args, "keepalive-time=250\n") != NULL);
    assert(strstr(args, "num-buffers=1\n") != NULL); // one fresh frame, then EOS
    assert(strstr(args, "videorate\n") != NULL);
    assert(strstr(args, "videoscale\n") != NULL);
    assert(strstr(args, caps) != NULL);
    assert(strstr(args, "fdsink\n") != NULL);
    assert(strstr(args, "fd=1\n") != NULL);
}

static void make_remote_pair(int sv[2]) {
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0);
}

static void test_gst_spawn(void) {
    char dir[] = "/tmp/opencode/portal-gst-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char exe[PATH_MAX];
    assert(snprintf(exe, sizeof(exe), "%s/gst-launch-1.0", dir) > 0);
    assert(test_executable[0] != '\0');
    assert(symlink(test_executable, exe) == 0);
    assert(setenv("BD_PORTAL_TEST_DIR", dir, 1) == 0);
    assert(setenv("PATH", dir, 1) == 0);
    bd_pw_remote_settle = 0;

    // Repeated one-shot calls consume new input and produce new output; no
    // frame or process is reused across calls.
    int primary[2];
    make_remote_pair(primary);
    bd_stream_count = 1;
    bd_stream_node[0] = 41;
    bd_stream_serial[0] = 987654;
    bd_pw_fd = primary[0];
    const uint32_t markers[2] = {0x31, 0xa7};
    for (int call = 0; call < 2; ++call) {
        uint8_t marker = (uint8_t)markers[call];
        assert(write_all(primary[1], &marker, 1) == 0);
        uint8_t frame[16];
        int64_t got = portal_consume_gst(41, 2, 2, portal_pw_fd_for_stream(0), frame, sizeof(frame));
        assert(got == (int64_t)sizeof(frame));
        for (size_t i = 0; i < sizeof(frame); ++i) assert(frame[i] == (uint8_t)(marker + i * 13u));
        assert(fcntl(primary[0], F_GETFD) >= 0); // parent retains its authorization
    }
    char args[4096], caps[160];
    snprintf(caps, sizeof(caps), "video/x-raw,format=RGBA,width=2,height=2");
    read_args(dir, "target-object=987654", args, sizeof(args));
    assert_pipeline_args(args, "target-object=987654", caps);
    close(primary[0]);
    close(primary[1]);

    // Concurrent children receive different authorized sockets as stdin. The
    // primary global fd and the secondary extra fd must never be interchanged.
    int secondaries[2];
    make_remote_pair(secondaries);
    bd_stream_count = 2;
    bd_stream_node[0] = 51;
    bd_stream_node[1] = 52;
    bd_stream_serial[0] = 1001;
    bd_stream_serial[1] = 2002;
    bd_stream_w[0] = bd_stream_w[1] = 2;
    bd_stream_h[0] = bd_stream_h[1] = 2;
    int primary_again[2];
    make_remote_pair(primary_again);
    bd_pw_fd = primary_again[0];
    bd_pw_extra_initialized = 1;
    bd_pw_extra_fd[0] = -1;
    bd_pw_extra_fd[1] = secondaries[0];
    assert(portal_pw_fd_for_stream(0) == primary_again[0]);
    assert(portal_pw_fd_for_stream(1) == secondaries[0]);

    pid_t pids[2] = {-1, -1};
    int outputs[2] = {-1, -1};
    int remotes[2] = {primary_again[0], secondaries[0]};
    uint8_t independent_markers[2] = {0x5c, 0xe3};
    for (int i = 0; i < 2; ++i) {
        assert(write_all(remotes[i] == primary_again[0] ? primary_again[1] : secondaries[1],
                         &independent_markers[i], 1) == 0);
        assert(portal_gst_spawn_child(bd_stream_node[i], 2, 2, portal_pw_fd_for_stream(i),
                                      &pids[i], &outputs[i]) == 0);
    }
    for (int i = 0; i < 2; ++i) {
        uint8_t frame[16];
        assert(read_all(outputs[i], frame, sizeof(frame)) == 0);
        for (size_t p = 0; p < sizeof(frame); ++p)
            assert(frame[p] == (uint8_t)(independent_markers[i] + p * 13u));
        assert(close(outputs[i]) == 0);
        int status = 0;
        assert(waitpid(pids[i], &status, 0) == pids[i]);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        assert(fcntl(remotes[i], F_GETFD) >= 0);
    }
    read_args(dir, "target-object=1001", args, sizeof(args));
    assert_pipeline_args(args, "target-object=1001", caps);
    read_args(dir, "target-object=2002", args, sizeof(args));
    assert_pipeline_args(args, "target-object=2002", caps);

    // Closed standard descriptors must not break the spawn actions: the
    // socket and capture pipe are relocated before their dup2 operations.
    // Valgrind owns stderr for its own spawn/log bookkeeping. Preserve that
    // one descriptor only under Valgrind; normal and ASan runs still close all
    // three descriptors and exercise the complete low-fd path.
    const char *preload = getenv("LD_PRELOAD");
    int preserve_valgrind_stderr = preload != NULL && strstr(preload, "vgpreload") != NULL;
    int saved_std[3] = {-1, -1, -1};
    for (int i = 0; i < 3; ++i) {
        if (i == 2 && preserve_valgrind_stderr) continue;
        saved_std[i] = fcntl(i, F_DUPFD_CLOEXEC, 3);
        assert(saved_std[i] >= 0);
    }
    for (int i = 0; i < 3; ++i) {
        if (i == 2 && preserve_valgrind_stderr) continue;
        assert(close(i) == 0);
    }
    int low_remote[2];
    make_remote_pair(low_remote);
    assert(low_remote[0] == 0 && low_remote[1] == 1);
    bd_stream_count = 1;
    bd_stream_node[0] = 53;
    bd_stream_serial[0] = 3003;
    bd_pw_fd = low_remote[0];
    uint8_t low_marker = 0x79;
    assert(write_all(low_remote[1], &low_marker, 1) == 0);
    uint8_t low_frame[16];
    int64_t low_got = portal_consume_gst(53, 2, 2, low_remote[0], low_frame, sizeof(low_frame));
    assert(low_got == (int64_t)sizeof(low_frame));
    for (size_t i = 0; i < sizeof(low_frame); ++i)
        assert(low_frame[i] == (uint8_t)(low_marker + i * 13u));
    assert(fcntl(low_remote[0], F_GETFD) >= 0);
    assert(close(low_remote[0]) == 0);
    assert(close(low_remote[1]) == 0);
    for (int i = 0; i < 3; ++i) {
        if (i == 2 && preserve_valgrind_stderr) continue;
        assert(dup2(saved_std[i], i) == i);
        assert(close(saved_std[i]) == 0);
    }
    bd_pw_fd = -1;
    bd_stream_count = 0;
    read_args(dir, "target-object=3003", args, sizeof(args));
    assert_pipeline_args(args, "target-object=3003", caps);

    // Exercise the authorized capture core without opening D-Bus. An exactly
    // aligned frame goes straight to the destination; a clipped request still
    // uses the temporary frame and composition path.
    snprintf(bd_session, sizeof(bd_session), "/blooddrive/test");
    blooddrive_portal_batch_scope(0);
    bd_stream_count = 1;
    bd_stream_node[0] = 61;
    bd_stream_serial[0] = 4004;
    bd_stream_x[0] = bd_stream_y[0] = 0;
    bd_stream_w[0] = bd_stream_h[0] = 2;
    bd_pw_fd = secondaries[0];
    uint8_t exact_marker = 0x42;
    assert(write_all(secondaries[1], &exact_marker, 1) == 0);
    uint8_t exact[16];
    assert(portal_capture_region_connected(NULL, exact, sizeof(exact), 2, 2, 0, 0) == 16);
    for (size_t i = 0; i < sizeof(exact); ++i) assert(exact[i] == (uint8_t)(exact_marker + i * 13u));
    read_args(dir, "target-object=4004", args, sizeof(args));
    assert_pipeline_args(args, "target-object=4004", caps);

    uint8_t clip_marker = 0x43;
    assert(write_all(secondaries[1], &clip_marker, 1) == 0);
    uint8_t clipped[32];
    assert(portal_capture_region_connected(NULL, clipped, sizeof(clipped), 4, 2, -1, 0) == 32);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            size_t p = ((size_t)y * 4u + (size_t)x) * 4u;
            if (x == 1 || x == 2) {
                size_t source_pixel = (size_t)y * 2u + (size_t)(x - 1);
                for (size_t c = 0; c < 4; ++c)
                    assert(clipped[p + c] == (uint8_t)(clip_marker + (source_pixel * 4u + c) * 13u));
            } else {
                for (size_t c = 0; c < 4; ++c) assert(clipped[p + c] == 0);
            }
        }
    }

    // A region intersecting only the secondary stream must use that stream's
    // extra authorized remote, not the primary global descriptor.
    bd_stream_count = 2;
    bd_stream_node[0] = 62;
    bd_stream_node[1] = 63;
    bd_stream_serial[0] = 4005;
    bd_stream_serial[1] = 4006;
    bd_stream_x[0] = 100;
    bd_stream_x[1] = 0;
    bd_stream_y[0] = bd_stream_y[1] = 0;
    bd_stream_w[0] = bd_stream_w[1] = 2;
    bd_stream_h[0] = bd_stream_h[1] = 2;
    bd_pw_fd = primary_again[0];
    bd_pw_extra_initialized = 1;
    bd_pw_extra_fd[0] = -1;
    bd_pw_extra_fd[1] = secondaries[0];
    uint8_t secondary_marker = 0x64;
    assert(write_all(secondaries[1], &secondary_marker, 1) == 0);
    uint8_t secondary[16];
    assert(portal_capture_region_connected(NULL, secondary, sizeof(secondary), 2, 2, 0, 0) == 16);
    for (size_t i = 0; i < sizeof(secondary); ++i)
        assert(secondary[i] == (uint8_t)(secondary_marker + i * 13u));
    read_args(dir, "target-object=4006", args, sizeof(args));
    assert_pipeline_args(args, "target-object=4006", caps);
    assert(fcntl(primary_again[0], F_GETFD) >= 0);
    assert(fcntl(secondaries[0], F_GETFD) >= 0);
    bd_session[0] = '\0';
    bd_stream_count = 0;
    bd_pw_fd = -1;
    bd_pw_extra_fd[1] = -1;
    bd_pw_extra_initialized = 0;

    close(primary_again[0]);
    close(primary_again[1]);
    close(secondaries[0]);
    close(secondaries[1]);
    bd_pw_fd = -1;
    bd_pw_extra_fd[1] = -1;
    bd_pw_extra_initialized = 0;
    bd_stream_count = 0;

    const char *sources[] = {
        "target-object=987654", "target-object=1001", "target-object=2002", "target-object=3003",
        "target-object=4004", "target-object=4006"
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        char path[PATH_MAX];
        assert(snprintf(path, sizeof(path), "%s/%s.args", dir, sources[i]) > 0);
        assert(unlink(path) == 0);
    }
    assert(unlink(exe) == 0);
    assert(rmdir(dir) == 0);
    assert(unsetenv("BD_PORTAL_TEST_DIR") == 0);
    puts("fake gst spawn, region composition, fd ownership, independent remotes, and fresh frames passed");
}

int main(int argc,char **argv) {
    const char *slash = strrchr(argv[0], '/');
    const char *program = slash ? slash + 1 : argv[0];
    if (!strcmp(program, "gst-launch-1.0")) return fake_gst_main(argc, argv);
    assert(save_test_executable(argv[0]) == 0);
    compare();
    test_batch_scope();
    test_gst_spawn();
    if (argc>1 && !strcmp(argv[1],"--bench")) benchmark();
    return 0;
}
