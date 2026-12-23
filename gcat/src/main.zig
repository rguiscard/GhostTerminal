const std = @import("std");
const Io = std.Io;
const gcat = @import("gcat");

const usage =
    \\Usage: gcat [options] <image-file>
    \\
    \\Render an image in a Kitty-graphics-capable terminal.
    \\
    \\Options:
    \\  --scale <ratio>   Scale the image by ratio (e.g. 0.4, 1.2; 1 = original)
    \\  --fit-width       Scale the image to the terminal width
    \\  --fit-height      Scale the image to the terminal height
    \\  --help            Show this help
    \\
    \\--scale, --fit-width and --fit-height are mutually exclusive.
    \\
;

const Mode = enum { none, scale, width, height };

const Options = struct {
    mode: Mode = .none,
    ratio: f32 = 1.0,
    path: ?[]const u8 = null,
};

fn parseArgs(args: []const [:0]const u8, show_help: bool) !Options {
    var opts: Options = .{};
    var i: usize = 1;
    while (i < args.len) : (i += 1) {
        const arg = args[i];
        if (std.mem.eql(u8, arg, "--help") or std.mem.eql(u8, arg, "-h")) {
            if (show_help) {
                std.debug.print("{s}", .{usage});
                std.process.exit(0);
            }
        } else if (std.mem.eql(u8, arg, "--scale")) {
            if (opts.mode != .none) return error.ConflictingOptions;
            i += 1;
            if (i >= args.len) return error.MissingScaleValue;
            opts.ratio = std.fmt.parseFloat(f32, args[i]) catch return error.InvalidScaleValue;
            if (!(opts.ratio > 0)) return error.InvalidScaleValue;
            opts.mode = .scale;
        } else if (std.mem.eql(u8, arg, "--fit-width")) {
            if (opts.mode != .none) return error.ConflictingOptions;
            opts.mode = .width;
        } else if (std.mem.eql(u8, arg, "--fit-height")) {
            if (opts.mode != .none) return error.ConflictingOptions;
            opts.mode = .height;
        } else if (std.mem.startsWith(u8, arg, "-")) {
            return error.UnknownOption;
        } else if (opts.path == null) {
            opts.path = arg;
        } else {
            return error.TooManyArguments;
        }
    }
    if (opts.path == null) return error.MissingImagePath;
    return opts;
}

pub fn main(init: std.process.Init) !void {
    const arena: std.mem.Allocator = init.arena.allocator();
    const io = init.io;

    const args = try init.minimal.args.toSlice(arena);
    const opts = parseArgs(args, true) catch |err| {
        var stderr_buf: [1024]u8 = undefined;
        var stderr_writer: Io.File.Writer = .init(.stderr(), io, &stderr_buf);
        const w = &stderr_writer.interface;
        try w.print("gcat: {s}\n\n{s}", .{ @errorName(err), usage });
        try w.flush();
        std.process.exit(2);
    };

    const gpa = init.gpa;

    const img = gcat.load(gpa, io, opts.path.?) catch |err| {
        std.debug.print("gcat: cannot load {s}: {s}\n", .{ opts.path.?, @errorName(err) });
        std.process.exit(1);
    };
    defer img.deinit(gpa);

    const term = gcat.terminalSize(io);
    const target = gcat.computeSize(
        .{ .width = img.width, .height = img.height },
        switch (opts.mode) {
            .none => .none,
            .scale => .scale,
            .width => .width,
            .height => .height,
        },
        opts.ratio,
        term,
    );

    const resized = gcat.resize(gpa, img, target) catch |err| {
        std.debug.print("gcat: resize failed: {s}\n", .{@errorName(err)});
        std.process.exit(1);
    };
    defer resized.deinit(gpa);

    var stdout_buffer: [8192]u8 = undefined;
    var stdout_writer: Io.File.Writer = .init(.stdout(), io, &stdout_buffer);
    try gcat.writeKitty(&stdout_writer.interface, resized, 1);
    try stdout_writer.interface.flush();
}
