// Focused native regressions for strict SHM canvas record handling.
#include "../blooddrive_wayland.c"
#include <assert.h>

static void init_outputs(struct bd_ctx *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->nouts = 2;
    snprintf(ctx->outs[0].name, sizeof(ctx->outs[0].name), "DP-1");
    snprintf(ctx->outs[1].name, sizeof(ctx->outs[1].name), "DP-2");
}

static void expect_invalid(struct bd_ctx *ctx, const char *records) {
    struct bd_canvas_slot slots[BD_MAX_OUTPUTS];
    int count = -1;
    assert(bd_parse_canvas_records(records, ctx, slots, &count) < 0);
}

int main(void) {
    struct bd_ctx ctx;
    init_outputs(&ctx);
    struct bd_canvas_slot slots[BD_MAX_OUTPUTS];
    int count = 0;
    const char valid[] = "DP-1\037-2\0373\037DP-2\0374\0375\037";
    assert(bd_parse_canvas_records(valid, &ctx, slots, &count) == 0);
    assert(count == 2);
    assert(slots[0].out == &ctx.outs[0] && slots[0].x == -2 && slots[0].y == 3);
    assert(slots[1].out == &ctx.outs[1] && slots[1].x == 4 && slots[1].y == 5);

    expect_invalid(&ctx, "DP-9\0370\0370\037");                 // unknown name
    expect_invalid(&ctx, "DP-1\0370\0370\037DP-1\0371\0371\037"); // duplicate
    expect_invalid(&ctx, "\0370\0370\037");                         // missing name
    expect_invalid(&ctx, "DP-1\0370\037");                         // missing y
    expect_invalid(&ctx, "DP-1\037not-a-number\0370\037");         // malformed x
    expect_invalid(&ctx, "DP-1\0370\0370\037extra\037");           // extra record field
    expect_invalid(&ctx, "DP-1\0370\0370");                        // missing final separator
    expect_invalid(&ctx, "DP-1\0370\0370\037\037");                // empty record
    expect_invalid(&ctx, "");                                      // no records
    puts("strict SHM canvas records passed");
    return 0;
}
