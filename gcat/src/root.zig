//! gcat core: decode an image, scale it, and emit a Kitty graphics escape
//! sequence for the terminal.
const std = @import("std");
const Io = std.Io;
const translated = @import("translated");

pub const Image = struct {
    width: u32,
    height: u32,
    /// Tightly packed RGBA, width * height * 4 bytes.
    rgba: []u8,

    pub fn deinit(self: Image, allocator: std.mem.Allocator) void {
        allocator.free(self.rgba);
    }
};

pub const Fit = enum {
    none,
    scale,
    width,
    height,
};

pub const Size = struct {
    width: u32,
    height: u32,
};

/// Decode an image file (PNG, JPEG, GIF, BMP, ...) into RGBA pixels.
pub fn load(allocator: std.mem.Allocator, io: Io, path: []const u8) !Image {
    const bytes = try Io.Dir.cwd().readFileAlloc(io, path, allocator, .limited(64 * 1024 * 1024));
    defer allocator.free(bytes);

    var w: c_int = 0;
    var h: c_int = 0;
    var channels: c_int = 0;
    const raw = translated.stbi_load_from_memory(
        bytes.ptr,
        @intCast(bytes.len),
        &w,
        &h,
        &channels,
        4,
    );
    if (raw == null) {
        return error.ImageDecodeFailed;
    }
    defer translated.stbi_image_free(raw);

    if (w <= 0 or h <= 0) return error.ImageDecodeFailed;
    const width: u32 = @intCast(w);
    const height: u32 = @intCast(h);
    const count = std.math.mul(usize, width, height) catch return error.ImageTooLarge;
    const pixels = std.math.mul(usize, count, 4) catch return error.ImageTooLarge;

    const rgba = try allocator.alloc(u8, pixels);
    errdefer allocator.free(rgba);
    @memcpy(rgba, raw[0..pixels]);

    return .{ .width = width, .height = height, .rgba = rgba };
}

/// Compute the target pixel size for the requested scaling mode.
///
/// `term` is the terminal size in cells. Cell dimensions are taken as 1 pixel
/// each, matching TIOCGWINSZ columns/rows (good enough for a prototype; the
/// terminal stretches the image to the requested pixel box).
pub fn computeSize(src: Size, mode: Fit, arg: f32, term: Size) Size {
    const sw: f32 = @floatFromInt(src.width);
    const sh: f32 = @floatFromInt(src.height);
    var tw: f32 = sw;
    var th: f32 = sh;

    switch (mode) {
        .none => {},
        .scale => {
            tw = sw * arg;
            th = sh * arg;
        },
        .width => {
            const target: f32 = @floatFromInt(term.width);
            const factor = target / sw;
            tw = target;
            th = sh * factor;
        },
        .height => {
            const target: f32 = @floatFromInt(term.height);
            const factor = target / sh;
            th = target;
            tw = sw * factor;
        },
    }

    // Never round to zero: an image always has at least one pixel per axis.
    return .{
        .width = @max(1, @as(u32, @intFromFloat(@round(tw)))),
        .height = @max(1, @as(u32, @intFromFloat(@round(th)))),
    };
}

/// Proportionally scale `img` to `target` using stb_image_resize2 (linear
/// light, default filter). Returns a new RGBA image owned by the caller.
pub fn resize(allocator: std.mem.Allocator, img: Image, target: Size) !Image {
    if (target.width == img.width and target.height == img.height) {
        const copy = try allocator.dupe(u8, img.rgba);
        return .{ .width = img.width, .height = img.height, .rgba = copy };
    }

    const count = std.math.mul(usize, target.width, target.height) catch return error.ImageTooLarge;
    const pixels = std.math.mul(usize, count, 4) catch return error.ImageTooLarge;
    const dst = try allocator.alloc(u8, pixels);
    errdefer allocator.free(dst);

    const ok = translated.stbir_resize_uint8_linear(
        img.rgba.ptr,
        @intCast(img.width),
        @intCast(img.height),
        0,
        dst.ptr,
        @intCast(target.width),
        @intCast(target.height),
        0,
        translated.STBIR_RGBA,
    );
    if (ok == null) return error.ImageResizeFailed;

    return .{ .width = target.width, .height = target.height, .rgba = dst };
}

pub const kitty_chunk_size = 4096;

/// Write a Kitty graphics protocol transmission (`a=T,f=32`) for `img`.
/// The base64 payload is split into `kitty_chunk_size` chunks; every chunk
/// but the last carries `m=1`.
pub fn writeKitty(writer: *Io.Writer, img: Image, image_id: u32) !void {
    const encoder = std.base64.standard.Encoder;
    const b64_len = encoder.calcSize(img.rgba.len);
    const b64 = try std.heap.page_allocator.alloc(u8, b64_len);
    defer std.heap.page_allocator.free(b64);
    const encoded = encoder.encode(b64, img.rgba);

    var offset: usize = 0;
    var first_header = true;
    while (offset < encoded.len) {
        const end = @min(offset + kitty_chunk_size, encoded.len);
        const more = end < encoded.len;
        if (first_header) {
            try writer.print(
                "\x1b_Ga=T,f=32,s={d},v={d},i={d},q=1,m={d};",
                .{ img.width, img.height, image_id, @intFromBool(more) },
            );
        } else {
            try writer.print("\x1b_Gm={d};", .{@intFromBool(more)});
        }
        try writer.writeAll(encoded[offset..end]);
        try writer.writeAll("\x1b\\");
        first_header = false;
        offset = end;
    }
}

/// Query the terminal size in cells with TIOCGWINSZ on stdout.
/// Falls back to 80x24 when the query fails (e.g. stdout is a pipe).
pub fn terminalSize(io: Io) Size {
    var ws: std.posix.winsize = .{ .row = 0, .col = 0, .xpixel = 0, .ypixel = 0 };
    const result = io.operate(.{ .device_io_control = .{
        .file = .stdout(),
        .code = std.posix.T.IOCGWINSZ,
        .arg = &ws,
    } }) catch return .{ .width = 80, .height = 24 };
    if (result.device_io_control < 0 or ws.col == 0 or ws.row == 0) {
        return .{ .width = 80, .height = 24 };
    }
    return .{ .width = ws.col, .height = ws.row };
}

test "computeSize keeps natural size without scaling" {
    const src: Size = .{ .width = 100, .height = 50 };
    const term: Size = .{ .width = 80, .height = 24 };
    const got = computeSize(src, .none, 1, term);
    try std.testing.expectEqual(src, got);
}

test "computeSize scales by ratio" {
    const src: Size = .{ .width = 100, .height = 50 };
    const term: Size = .{ .width = 80, .height = 24 };
    try std.testing.expectEqual(Size{ .width = 40, .height = 20 }, computeSize(src, .scale, 0.4, term));
    try std.testing.expectEqual(Size{ .width = 120, .height = 60 }, computeSize(src, .scale, 1.2, term));
}

test "computeSize fits width and height proportionally" {
    const src: Size = .{ .width = 100, .height = 50 };
    const term: Size = .{ .width = 80, .height = 24 };
    try std.testing.expectEqual(Size{ .width = 80, .height = 40 }, computeSize(src, .width, 0, term));
    try std.testing.expectEqual(Size{ .width = 48, .height = 24 }, computeSize(src, .height, 0, term));
}

test "computeSize never rounds down to zero" {
    const src: Size = .{ .width = 1000, .height = 1 };
    const term: Size = .{ .width = 80, .height = 24 };
    const got = computeSize(src, .height, 0, term);
    try std.testing.expect(got.width >= 1);
    try std.testing.expectEqual(@as(u32, 24), got.height);
}
