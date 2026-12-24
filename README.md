# Ghost Terminal

This is a ported terminal of Haiku OS to use libghostty-vt.
Besides common functions, it also support Kitty keyboard and graphics.
It is a prototype and experiment.

[1] https://lib.ghostty.org/vt/

## Build

### Zig

You need to get a working version of Zig. There is one at [ZigOnHaiku](https://github.com/rguiscard/ZigOnHaiku).
Download the release tarball, extract it and add `zig` executable to `PATH` in `~/config/settings/profile`.

```
export PATH="/boot/home/zig-x86_64-haiku-0.17.1/bin:$PATH"

```

Test `zig` by running `zig version` or `zig env`.

### libghostty-vt

At [Installing](https://lib.ghostty.org/vt/installing.html) section of `libghostty-vt`,
you can download `libghostty-vt-VERSION.tar.gz` and `libghostty-vt-VERSION-deps.tar.gz`.
Because the bug of `zig`, you cannot fetch the dependencies.
Thus, You need the `libghostty-vt-VERSION-deps.tar.gz`.

Extract both files and run:

```
$ cd libghostty-vt-1.1.0
$ zig build --system ../libghostty-vt-1.1.0-deps --prefix ~/libghostty-build -Doptimize=ReleaseFast
```

It may run slow for the first time. It is normal. It is building its cache.
Libraries and headers are created at `~/libghostty-build` specified by `--prefix`.

### Build Ghost Terminal

Check your `GhystyTerminal/Makefile`. It has `libghostty-vt` libraries specified.

```
LIBPATHS = /boot/home/libghostty-build/usr/lib
```

Then you can build it.

```
$ cd GhostyTerminal
$ make
```

And run it locally:

```
$ export LIBRARY_PATH="/boot/home/libghostty-build/user/lib:$LIBRARY_PATH"
$ ./objects.x86_64-cc15-release/GhostTerminal
```

### Example

Here is a screenshot of [nanotodon.zig](https://github.com/rguiscard/nanotodon.zig) running inside:

![Screenshot](nanotodon.png)

## gcat

This is a small tool written in zig to display image on GhostTerminal using kitty graphic protocol.
You can compile and run it like this:

```
$ cd gcat
$ zig build
$ zig build run -- /boot/system/data/artwork/HAIKU\ logo\ -\ white\ on\ blue\ -\ normal.png
```

![Screenshot](gcat/gcat.png)

## Known Bugs

