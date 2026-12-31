const std = @import("std");

/// Build of NextEditor.
///
///   zig build                      build into zig-out/bin, with the files that come with the editor beside it
///   zig build run -- <folder>      build and open it
///   zig build --prefix app         build another copy, so that the one that is open does not hold its files
///   zig build release -Dtarget=x86_64-windows-gnu    what the person installs, in zig-out/release (docs/specs/release.md)
pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.option(std.builtin.OptimizeMode, "optimize", "Optimization mode") orelse .ReleaseFast;
    switch (target.result.os.tag) {
        .windows => {},
        .linux => return buildForLinux(b, target, optimize),
        else => @panic("the editor runs only on Windows and Linux for now"),
    }
    const official = b.option(bool, "official", "Only for the release workflow: the editor looks for newer releases on GitHub") orelse false;
    const resource: std.Build.Module.RcSourceFile = .{ .file = b.path("assets/nexteditor.rc"), .flags = b.dupeStrings(if (official) &.{ "/DVERSION=" ++ version, "/DVERSION_NUMBERS=" ++ version_numbers, "/DOFFICIAL" } else &.{ "/DVERSION=" ++ version, "/DVERSION_NUMBERS=" ++ version_numbers }) };

    const module = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    for ([_][]const u8{ "imgui", "imgui/backends", "imgui/misc/cpp", "stb", "nlohmann" }) |path|
        module.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
    module.addCSourceFiles(.{ .root = b.path("thirdparty/imgui"), .files = &.{
        "imgui.cpp",                     "imgui_draw.cpp",              "imgui_tables.cpp", "imgui_widgets.cpp",
        "backends/imgui_impl_win32.cpp", "backends/imgui_impl_dx11.cpp", "misc/cpp/imgui_stdlib.cpp",
    }, .flags = &.{ "-std=c++23", "-DIMGUI_IMPL_WIN32_DISABLE_GAMEPAD", "-DIMGUI_ENABLE_TEST_ENGINE", "-DIMGUI_USE_WCHAR32" } });

    // Includes name the folder: #include "code/code_view.h"
    module.addIncludePath(b.path("src"));
    module.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "", &.{ updater, asker, bridge, "nexthost/", "nextvoice/" }, .windows), .flags = &flags });
    for ([_][]const u8{ "d3d11", "d2d1", "dxgi", "d3dcompiler_47", "dwmapi", "imm32", "gdi32", "user32", "shell32", "ole32", "psapi", "winhttp", "comdlg32", "dbghelp", "advapi32", "bcrypt", "crypt32", "ntdll", "wevtapi", "version" }) |library|
        module.linkSystemLibrary(library, .{});
    module.addWin32ResourceFile(resource);

    // The manifest makes Windows give its messages in UTF-8. In the language of the person they have accents, which break JSON.
    const exe = b.addExecutable(.{ .name = "nexteditor", .root_module = module, .win32_manifest = b.path("src/platform/utf8.manifest") });
    exe.subsystem = .Windows;
    b.installArtifact(exe);
    for ([_][]const u8{ "assets", "bin", "settings", "python", "plugin_template", "extension" }) |folder|
        b.installDirectory(.{ .source_dir = b.path(folder), .install_dir = .bin, .install_subdir = folder, .exclude_extensions = &.{ ".pyc", ".rc" } });
    // Python for the mods. The editor loads it when the first one runs, so nothing is linked with it.
    b.installDirectory(.{ .source_dir = b.dependency("python", .{}).path("."), .install_dir = .bin, .install_subdir = "python/runtime", .exclude_extensions = &.{ ".cat", "pythonw.exe" } });

    const update = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    update.addIncludePath(b.path("src"));
    update.addCSourceFiles(.{ .root = b.path("src"), .files = &.{ updater, "platform/files.cpp", "platform/process.cpp" }, .flags = &flags });
    for ([_][]const u8{ "user32", "shell32", "ole32", "advapi32" }) |library| update.linkSystemLibrary(library, .{});
    update.addWin32ResourceFile(resource);
    const update_exe = b.addExecutable(.{ .name = "nextupdate", .root_module = update, .win32_manifest = b.path("src/platform/utf8.manifest") });
    update_exe.subsystem = .Windows;
    b.installArtifact(update_exe);

    // A console program, because ssh reads its answer from the output.
    const askpass = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    askpass.addIncludePath(b.path("src"));
    askpass.addCSourceFiles(.{ .root = b.path("src"), .files = &.{asker}, .flags = &flags });
    askpass.linkSystemLibrary("shell32", .{});
    askpass.addWin32ResourceFile(resource);
    const askpass_exe = b.addExecutable(.{ .name = "nextaskpass", .root_module = askpass, .win32_manifest = b.path("src/platform/utf8.manifest") });
    askpass_exe.subsystem = .Console;
    b.installArtifact(askpass_exe);

    // Between Chrome and the agents. Chrome starts it.
    const browser = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    browser.addIncludePath(b.path("src"));
    browser.addSystemIncludePath(b.path("thirdparty/nlohmann"));
    browser.addCSourceFiles(.{ .root = b.path("src"), .files = &.{ bridge, "platform/files.cpp", "platform/process.cpp", "remote/channel.cpp" }, .flags = &flags });
    for ([_][]const u8{ "user32", "shell32", "ole32", "advapi32", "bcrypt" }) |library| browser.linkSystemLibrary(library, .{});
    browser.addWin32ResourceFile(resource);
    const browser_exe = b.addExecutable(.{ .name = "nextbrowser", .root_module = browser, .win32_manifest = b.path("src/platform/utf8.manifest") });
    browser_exe.subsystem = .Windows;
    b.installArtifact(browser_exe);

    // The host. A part of it is a folder in src/nexthost/, and needs nothing here unless it uses more of the editor.
    const host = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    host.addIncludePath(b.path("src"));
    for ([_][]const u8{ "stb", "nlohmann" }) |path| host.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
    host.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "nexthost/", &.{}, .windows), .flags = &flags });
    host.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "platform/", &draws, .windows), .flags = &flags });
    host.addCSourceFiles(.{ .root = b.path("src"), .files = &shared_with_host, .flags = &flags });
    for ([_][]const u8{ "user32", "shell32", "ole32", "psapi", "winhttp", "ws2_32", "dbghelp", "advapi32", "bcrypt", "crypt32", "ntdll", "wevtapi" }) |library| host.linkSystemLibrary(library, .{});
    host.addWin32ResourceFile(resource);
    const host_exe = b.addExecutable(.{ .name = "nexthost", .root_module = host, .win32_manifest = b.path("src/platform/utf8.manifest") });
    host_exe.subsystem = .Windows;
    b.installArtifact(host_exe);

    // The folder that the installer and the zip have: the same files, where nextupdate.exe looks for them, with the licenses.
    const release = b.step("release", "Write zig-out/release, for the installer and the zip");
    if (optimize == .Debug) release.dependOn(&b.addFail("a release is not a Debug build").step);
    if (target.query.isNativeCpu()) release.dependOn(&b.addFail("made for the processor of this computer only: add -Dtarget=x86_64-windows-gnu").step);
    const emptied = b.addRemoveDirTree(.{ .cwd_relative = b.getInstallPath(.prefix, "release") });
    // What names the places in a crash report is large, and only who reads the report needs it.
    const release_symbols: std.Build.InstallDir = .{ .custom = "release-symbols" };
    const symbols_emptied = b.addRemoveDirTree(.{ .cwd_relative = b.getInstallPath(release_symbols, "") });
    emptied.step.dependOn(&symbols_emptied.step);
    const release_app: std.Build.InstallDir = .{ .custom = "release/app/current" };
    for (b.getInstallStep().dependencies.items) |step| {
        const copy = if (step.cast(std.Build.Step.InstallArtifact)) |program|
            &b.addInstallArtifact(program.artifact, .{ .dest_dir = .{ .override = release_app }, .pdb_dir = .{ .override = release_symbols } }).step
        else if (step.cast(std.Build.Step.InstallDir)) |folder| copy: {
            var options = folder.options;
            options.install_dir = release_app;
            break :copy &b.addInstallDirectory(options).step;
        } else std.debug.panic("the release does not know how to copy \"{s}\"", .{step.name});
        copy.dependOn(&emptied.step);
        release.dependOn(copy);
    }
    const updater_beside = b.addInstallArtifact(update_exe, .{ .dest_dir = .{ .override = .{ .custom = "release/app" } }, .pdb_dir = .disabled });
    updater_beside.step.dependOn(&emptied.step);
    release.dependOn(&updater_beside.step);
    for ([_][2][]const u8{
        .{ "LICENSE", "LICENSE" },
        .{ "thirdparty/imgui/LICENSE.txt", "licenses/imgui.txt" },
        .{ "thirdparty/stb/LICENSE", "licenses/stb.txt" },
        .{ "thirdparty/nlohmann/LICENSE.MIT", "licenses/nlohmann-json.txt" },
        .{ "assets/icons/LICENSE", "licenses/lucide.txt" },
        .{ "assets/icons/LICENSE-logos", "licenses/lobehub-icons.txt" },
        .{ "thirdparty/cpython/LICENSE.txt", "licenses/cpython.txt" },
    }) |license| {
        const copy = b.addInstallFileWithDir(b.path(license[0]), release_app, license[1]);
        copy.step.dependOn(&emptied.step);
        release.dependOn(&copy.step);
    }

    const run = b.addRunArtifact(exe);
    run.step.dependOn(b.getInstallStep());
    if (b.args) |args| run.addArgs(args);
    b.step("run", "Build and open the editor").dependOn(&run.step);
}

/// The editor alone, for the computer that builds it. nextupdate, nextaskpass and nexthost are of Windows for now, and so is the
/// Python for the mods. What it needs of the system: docs/linux.md.
fn buildForLinux(b: *std.Build, target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode) void {
    const module = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    for ([_][]const u8{ "imgui", "imgui/backends", "imgui/misc/cpp", "stb", "nlohmann" }) |path|
        module.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
    module.addCSourceFiles(.{ .root = b.path("thirdparty/imgui"), .files = &.{
        "imgui.cpp",                    "imgui_draw.cpp",                   "imgui_tables.cpp", "imgui_widgets.cpp",
        "backends/imgui_impl_glfw.cpp", "backends/imgui_impl_opengl3.cpp", "misc/cpp/imgui_stdlib.cpp",
    }, .flags = &.{ "-std=c++23", "-DIMGUI_ENABLE_TEST_ENGINE", "-DIMGUI_USE_WCHAR32" } });
    module.addIncludePath(b.path("src"));
    module.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "", &.{ updater, asker, bridge, "nexthost/", "nextvoice/", "platform/screen_beat.cpp", "bar/bar_", "bar/draw_bar.cpp", "remote/host_copy.cpp" }, .linux), .flags = &flags });
    for ([_][]const u8{ "glfw3", "gl", "x11", "xcb", "libcurl" }) |library| module.linkSystemLibrary(library, .{ .use_pkg_config = .force });

    const exe = b.addExecutable(.{ .name = "nexteditor", .root_module = module });
    b.installArtifact(exe);
    for ([_][]const u8{ "assets", "bin", "settings", "python", "plugin_template", "extension" }) |folder|
        b.installDirectory(.{ .source_dir = b.path(folder), .install_dir = .bin, .install_subdir = folder, .exclude_extensions = &.{ ".pyc", ".rc", ".cmd" } });

    const run = b.addRunArtifact(exe);
    run.step.dependOn(b.getInstallStep());
    if (b.args) |args| run.addArgs(args);
    b.step("run", "Build and open the editor").dependOn(&run.step);
}

/// The version of the programs, the installer and the zips.
const version = @import("build.zig.zon").version;
const version_numbers = numbers: {
    var text = version[0..].*;
    for (&text) |*letter| if (letter.* == '.') {
        letter.* = ',';
    };
    break :numbers text;
};
/// The program nextupdate.exe, which is not a part of the editor.
const updater = "update/update_main.cpp";
/// The program nextaskpass.exe, which answers ssh for the editor.
const asker = "git/askpass_main.cpp";
/// The program nextbrowser.exe, which Chrome starts.
const bridge = "browser/bridge_main.cpp";
/// What needs a window, so the host has none of it.
const draws = [_][]const u8{ "platform/host.cpp", "platform/ico.cpp", "platform/live_texture.cpp", "platform/read_picture.cpp", "platform/screen_beat.cpp" };
/// What the host uses of the other folders of the editor.
const shared_with_host = [_][]const u8{ "agent/claude_link.cpp", "remote/channel.cpp", "remote/kept_pipe.cpp", "remote/parameters.cpp", "settings/settings.cpp", "terminal/pseudo_console.cpp" };
const of_linux = "_linux.cpp";
const flags = [_][]const u8{ "-std=c++23", "-Wall", "-Wextra", "-Werror", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-DIMGUI_ENABLE_TEST_ENGINE", "-DIMGUI_USE_WCHAR32" };

/// Every .cpp of a folder whose path in it begins with `start` and with none of `others`, in the same order each time so that the
/// cache is of use. What Linux does in another way is in a file beside the one of Windows: process_linux.cpp takes the place of
/// process.cpp.
fn sources(b: *std.Build, folder: []const u8, start: []const u8, others: []const []const u8, system: std.Target.Os.Tag) []const []const u8 {
    var files: std.ArrayList([]const u8) = .empty;
    var root = b.build_root.handle.openDir(folder, .{ .iterate = true }) catch @panic("no folder of sources");
    defer root.close();
    var walker = root.walk(b.allocator) catch @panic("out of memory");
    next: while (walker.next() catch @panic("the sources cannot be read")) |entry| {
        if (entry.kind != .file or !std.mem.endsWith(u8, entry.basename, ".cpp")) continue;
        const path = b.dupe(entry.path);
        std.mem.replaceScalar(u8, path, '\\', '/');
        if (!std.mem.startsWith(u8, path, start)) continue;
        for (others) |other| if (std.mem.startsWith(u8, path, other)) continue :next;
        if (std.mem.endsWith(u8, path, of_linux)) {
            if (system != .linux) continue;
        } else if (system == .linux) {
            const other = b.fmt("{s}{s}", .{ path[0 .. path.len - ".cpp".len], of_linux });
            if (root.access(other, .{})) |_| continue else |_| {}
        }
        files.append(b.allocator, path) catch @panic("out of memory");
    }
    std.mem.sort([]const u8, files.items, {}, struct {
        fn before(_: void, left: []const u8, right: []const u8) bool {
            return std.mem.lessThan(u8, left, right);
        }
    }.before);
    return files.items;
}
