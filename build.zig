const std = @import("std");

/// Build of NextEditor.
///
///   zig build                      build into zig-out/bin, with the files that come with the editor beside it
///   zig build run -- <folder>      build and open it
///   zig build --prefix app         build another copy, so that the one that is open does not hold its files
///   zig build release -Dtarget=x86_64-windows-gnu    what the person installs, in zig-out/release, with Rust (docs/specs/release.md)
pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.option(std.builtin.OptimizeMode, "optimize", "Optimization mode") orelse .ReleaseFast;

    // The program inside of containers, for Linux, in one file without libraries. Both are made on Windows in some seconds.
    const nextbox = b.step("nextbox", "Build the program that goes into containers, for Linux");
    for ([_]std.Target.Cpu.Arch{ .x86_64, .aarch64 }) |processor| {
        const box = b.createModule(.{
            .root_source_file = b.path("src/nextbox/main.zig"),
            .target = b.resolveTargetQuery(.{ .cpu_arch = processor, .os_tag = .linux, .abi = .musl }),
            .optimize = .ReleaseSafe,
            .strip = true,
            .single_threaded = true,
        });
        const box_exe = b.addExecutable(.{ .name = b.fmt("nextbox-{s}", .{@tagName(processor)}), .root_module = box });
        const placed = b.addInstallArtifact(box_exe, .{});
        nextbox.dependOn(&placed.step);
        b.getInstallStep().dependOn(&placed.step);
    }

    if (target.result.os.tag == .linux) {
        const linux_module = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        for ([_][]const u8{ "imgui", "imgui/backends", "imgui/misc/cpp", "stb", "nlohmann" }) |path|
            linux_module.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
        linux_module.addCSourceFiles(.{ .root = b.path("thirdparty/imgui"), .files = &.{
            "imgui.cpp",                   "imgui_draw.cpp",               "imgui_tables.cpp", "imgui_widgets.cpp",
            "backends/imgui_impl_sdl3.cpp", "backends/imgui_impl_opengl3.cpp", "misc/cpp/imgui_stdlib.cpp",
        }, .flags = &.{ "-std=c++23", "-DIMGUI_ENABLE_TEST_ENGINE", "-DIMGUI_USE_WCHAR32" } });
        linux_module.addIncludePath(b.path("src"));
        linux_module.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "", &linux_excluded), .flags = &linux_flags_full });
        for ([_][]const u8{ "SDL3", "GL", "curl", "secret-1", "crypto", "pthread", "dl", "util" }) |library|
            linux_module.linkSystemLibrary(library, .{});

        const linux_exe = b.addExecutable(.{ .name = "nexteditor", .root_module = linux_module });
        const linux_installed = b.addInstallArtifact(linux_exe, .{});
        b.getInstallStep().dependOn(&linux_installed.step);
        for ([_][]const u8{ "assets", "bin", "settings", "python", "plugin_template", "extension" }) |folder|
            b.installDirectory(.{ .source_dir = b.path(folder), .install_dir = .bin, .install_subdir = folder, .exclude_extensions = &.{ ".pyc", ".rc" } });

        // Auxiliary Linux binaries (matching Windows outputs)
        const askpass_l = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        askpass_l.addIncludePath(b.path("src"));
        askpass_l.addCSourceFiles(.{ .root = b.path("src"), .files = &.{"git/askpass_main_linux.cpp"}, .flags = &linux_flags });
        const askpass_l_exe = b.addExecutable(.{ .name = "nextaskpass", .root_module = askpass_l });
        b.installArtifact(askpass_l_exe);

        const update_l = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        update_l.addIncludePath(b.path("src"));
        update_l.addCSourceFiles(.{ .root = b.path("src"), .files = &.{ "update/update_main_linux.cpp", "platform/files.cpp", "platform/process_linux.cpp" }, .flags = &linux_flags });
        const update_l_exe = b.addExecutable(.{ .name = "nextupdate", .root_module = update_l });
        b.installArtifact(update_l_exe);

        const browser_l = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        browser_l.addIncludePath(b.path("src"));
        browser_l.addSystemIncludePath(b.path("thirdparty/nlohmann"));
        browser_l.addCSourceFiles(.{ .root = b.path("src"), .files = &.{ "browser/bridge_main_linux.cpp", "platform/files.cpp", "platform/process_linux.cpp", "remote/channel_linux.cpp" }, .flags = &linux_flags });
        const browser_l_exe = b.addExecutable(.{ .name = "nextbrowser", .root_module = browser_l });
        b.installArtifact(browser_l_exe);

        const host_l = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        host_l.addIncludePath(b.path("src"));
        for ([_][]const u8{ "stb", "nlohmann" }) |path|
            host_l.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
        host_l.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "nexthost/", &.{
            "nexthost/host_main_linux.cpp",
            "nexthost/keep/keeper.cpp",
            "nexthost/services/own_keeper.cpp",
            "nexthost/team/look.cpp",
            "nexthost/team/replace.cpp",
        }), .flags = &linux_flags });
        host_l.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "platform/", &(draws ++ [_][]const u8{
            "platform/host_linux.cpp",
            "platform/linux_smoke_main.cpp",
            "platform/clipboard.cpp",
            "platform/watch.cpp",
            "platform/process.cpp",
            "platform/programs.cpp",
            "platform/crash_report.cpp",
            "platform/crash_writer.cpp",
            "platform/agent_ceiling.cpp",
            "platform/file_hash.cpp",
            "platform/file_types.cpp",
            "platform/guard.cpp",
            "platform/kept_process.cpp",
            "platform/look_back.cpp",
            "platform/move_files.cpp",
            "platform/piped_program.cpp",
            "platform/processors.cpp",
            "platform/recorder.cpp",
            "platform/reports.cpp",
            "platform/secret_text.cpp",
            "platform/shortcut.cpp",
            "platform/web.cpp",
            "platform/web_send.cpp",
            "platform/windows_log.cpp",
        })), .flags = &linux_flags });
        host_l.addCSourceFiles(.{ .root = b.path("src"), .files = &.{
            "agent/claude_link.cpp",
            "pulls/forge_program.cpp",
            "remote/channel_linux.cpp",
            "remote/kept_pipe_linux.cpp",
            "remote/parameters.cpp",
            "settings/settings.cpp",
            "terminal/pseudo_console_linux.cpp",
        }, .flags = &linux_flags });
        host_l.addCSourceFile(.{ .file = b.path("src/nextvoice/words.cpp"), .flags = &linux_flags });
        for ([_][]const u8{ "curl", "secret-1", "crypto", "pthread", "dl", "util" }) |library|
            host_l.linkSystemLibrary(library, .{});
        const host_l_exe = b.addExecutable(.{ .name = "nexthost", .root_module = host_l });
        b.installArtifact(host_l_exe);

        const voice_l = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        voice_l.addIncludePath(b.path("src"));
        for ([_][]const u8{ "sherpa-onnx", "nlohmann" }) |path|
            voice_l.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
        voice_l.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "nextvoice/", &.{
            "nextvoice/voice_main_linux.cpp",
            "nextvoice/devices.cpp",
            "nextvoice/windows_voice.cpp",
        }), .flags = &linux_flags });
        for ([_][]const u8{ "SDL3", "pthread", "dl" }) |library|
            voice_l.linkSystemLibrary(library, .{});
        const voice_l_exe = b.addExecutable(.{ .name = "nextvoice", .root_module = voice_l });
        b.installArtifact(voice_l_exe);

        const link_l = cargo(b, &.{});
        const link_l_program = b.addInstallBinFile(b.path("zig-out/link/release/nextlink"), "nextlink");
        link_l_program.step.dependOn(&link_l.step);
        b.step("link", "Build nextlink, with cargo").dependOn(&link_l_program.step);

        const linux_run = b.addRunArtifact(linux_exe);
        linux_run.step.dependOn(b.getInstallStep());
        if (b.args) |args| linux_run.addArgs(args);
        b.step("run", "Build and open NextEditor on Linux").dependOn(&linux_run.step);

        // Keep standalone SDL3+OpenGL3 host smoke target
        const linux_host = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        for ([_][]const u8{ "imgui", "imgui/backends", "imgui/misc/cpp", "stb", "nlohmann" }) |path|
            linux_host.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
        linux_host.addCSourceFiles(.{ .root = b.path("thirdparty/imgui"), .files = &.{
            "imgui.cpp",                   "imgui_draw.cpp",               "imgui_tables.cpp", "imgui_widgets.cpp",
            "backends/imgui_impl_sdl3.cpp", "backends/imgui_impl_opengl3.cpp", "misc/cpp/imgui_stdlib.cpp",
        }, .flags = &.{ "-std=c++23", "-DIMGUI_USE_WCHAR32" } });
        linux_host.addIncludePath(b.path("src"));
        linux_host.addCSourceFiles(.{ .root = b.path("src"), .files = &.{
            "platform/host_linux.cpp",
            "platform/files.cpp",
            "platform/clipboard_linux.cpp",
            "platform/live_texture_linux.cpp",
            "platform/watch_linux.cpp",
            "platform/process_linux.cpp",
            "platform/programs_linux.cpp",
            "platform/crash_report_linux.cpp",
            "terminal/pseudo_console_linux.cpp",
            "remote/channel_linux.cpp",
            "remote/kept_pipe_linux.cpp",
            "settings/settings.cpp",
            "ui/theme.cpp",
            "ui/emoji_font_linux.cpp",
            "ui/find_text.cpp",
            "ui/item_names.cpp",
            "ui/widgets.cpp",
            "code/text_buffer.cpp",
            "code/text_find.cpp",
            "code/languages.cpp",
            "code/syntax.cpp",
            "code/blocks.cpp",
            "code/code_view.cpp",
            "code/draw_code.cpp",
            "code/code_keys.cpp",
            "code/code_help.cpp",
            "platform/stb.cpp",
            "platform/linux_smoke_main.cpp",
        }, .flags = &linux_flags });
        for ([_][]const u8{ "SDL3", "GL", "pthread", "dl", "util" }) |library|
            linux_host.linkSystemLibrary(library, .{});
        const smoke_exe = b.addExecutable(.{ .name = "nexteditor-host-linux", .root_module = linux_host });
        const smoke_installed = b.addInstallArtifact(smoke_exe, .{});
        b.step("linux-host", "Build the Linux SDL3 + OpenGL3 host smoke executable").dependOn(&smoke_installed.step);
        return;
    }

    if (target.result.os.tag != .windows) @panic("the editor runs only on Windows and Linux for now");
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
    module.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "", &.{ updater, asker, bridge, "nexthost/", "nextvoice/", "platform/linux_smoke_main.cpp" }), .flags = &flags });
    for ([_][]const u8{ "d3d11", "d2d1", "dxgi", "d3dcompiler_47", "dwmapi", "imm32", "gdi32", "user32", "shell32", "ole32", "psapi", "winhttp", "comdlg32", "dbghelp", "advapi32", "bcrypt", "crypt32", "ntdll", "wevtapi", "version", "ws2_32" }) |library|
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
    host.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "nexthost/", &.{
        "nexthost/host_main_linux.cpp",
        "nexthost/keep/keeper_linux.cpp",
        "nexthost/services/own_keeper_linux.cpp",
        "nexthost/team/look_linux.cpp",
        "nexthost/team/replace_linux.cpp",
    }), .flags = &flags });
    host.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "platform/", &(draws ++ [_][]const u8{ "platform/linux_smoke_main.cpp", "platform/linux_platform.cpp" })), .flags = &flags });
    host.addCSourceFiles(.{ .root = b.path("src"), .files = &shared_with_host, .flags = &flags });
    host.addCSourceFile(.{ .file = b.path("src/nextvoice/words.cpp"), .flags = &flags }); // it compares names by their sound
    for ([_][]const u8{ "user32", "shell32", "ole32", "psapi", "winhttp", "ws2_32", "dbghelp", "advapi32", "bcrypt", "crypt32", "ntdll", "wevtapi", "rstrtmgr" }) |library| host.linkSystemLibrary(library, .{});
    host.addWin32ResourceFile(resource);
    const host_exe = b.addExecutable(.{ .name = "nexthost", .root_module = host, .win32_manifest = b.path("src/platform/utf8.manifest") });
    host_exe.subsystem = .Windows;
    b.installArtifact(host_exe);

    // The voice of the assistant. Its library and its models are not here: the host downloads them when the person turns the voice on.
    const voice = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    voice.addIncludePath(b.path("src"));
    for ([_][]const u8{ "sherpa-onnx", "nlohmann" }) |path| voice.addSystemIncludePath(b.path(b.fmt("thirdparty/{s}", .{path})));
    voice.addCSourceFiles(.{ .root = b.path("src"), .files = sources(b, "src", "nextvoice/", &.{
        "nextvoice/voice_main_linux.cpp",
        "nextvoice/devices_linux.cpp",
        "nextvoice/windows_voice_linux.cpp",
    }), .flags = &flags });
    for ([_][]const u8{ "user32", "shell32", "ole32", "advapi32" }) |library| voice.linkSystemLibrary(library, .{});
    voice.addWin32ResourceFile(resource);
    const voice_exe = b.addExecutable(.{ .name = "nextvoice", .root_module = voice, .win32_manifest = b.path("src/platform/utf8.manifest") });
    voice_exe.subsystem = .Windows;
    voice_exe.mingw_unicode_entry_point = true;
    b.installArtifact(voice_exe);

    // The folder that the installer and the zip have: the same files, where nextupdate.exe looks for them, with the licenses. nextlink.exe is added below.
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
            &b.addInstallArtifact(program.artifact, .{ .dest_dir = .{ .override = release_app }, .pdb_dir = if (program.artifact.producesPdbFile()) .{ .override = release_symbols } else .disabled }).step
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
        .{ "thirdparty/sherpa-onnx/LICENSE", "licenses/sherpa-onnx.txt" },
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

    // The network of a team is in Rust. Only this step and the release ask for it, so who builds the editor needs no Rust.
    const link = cargo(b, &.{});
    const link_program = b.addInstallBinFile(b.path("zig-out/link/release/nextlink.exe"), "nextlink.exe");
    link_program.step.dependOn(&link.step);
    b.step("link", "Build nextlink.exe, with cargo").dependOn(&link_program.step);

    // In a release it is for the processor of any PC, whatever the person set for their own Rust. Nothing is downloaded here: the
    // licenses come first, and say so when a crate is missing.
    const licenses = std.Build.Step.Run.create(b, "write the licenses of nextlink.exe");
    licenses.addFileArg(b.dependency("python", .{}).path("python.exe"));
    licenses.addArg("-B");
    licenses.addFileArg(b.path("scripts/link_licenses.py"));
    const license_texts = licenses.addOutputDirectoryArg("licenses");
    licenses.has_side_effects = true;
    const rust_target = "x86_64-pc-windows-msvc";
    const release_link = cargo(b, &.{ "--offline", "--target", rust_target });
    release_link.setEnvironmentVariable("CARGO_ENCODED_RUSTFLAGS", "-C\x1ftarget-feature=+crt-static"); // as link/.cargo
    release_link.step.dependOn(&licenses.step);
    const link_placed = b.addInstallFileWithDir(b.path("zig-out/link/" ++ rust_target ++ "/release/nextlink.exe"), release_app, "nextlink.exe");
    link_placed.step.dependOn(&release_link.step);
    const licenses_placed = b.addInstallDirectory(.{ .source_dir = license_texts, .install_dir = release_app, .install_subdir = "licenses" });
    for ([_]*std.Build.Step{ &link_placed.step, &licenses_placed.step }) |placed| {
        placed.dependOn(&emptied.step);
        release.dependOn(placed);
    }
}

/// Builds nextlink.exe in zig-out/link.
fn cargo(b: *std.Build, more: []const []const u8) *std.Build.Step.Run {
    const build_link = b.addSystemCommand(&.{ "cargo", "build", "--release", "--locked", "--package", "nextlink" });
    build_link.addArgs(more);
    build_link.setCwd(b.path("link")); // cargo reads link/.cargo only from there
    build_link.setEnvironmentVariable("CARGO_TARGET_DIR", b.pathFromRoot("zig-out/link"));
    build_link.has_side_effects = true;
    return build_link;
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
const shared_with_host = [_][]const u8{ "agent/claude_link.cpp", "pulls/forge_program.cpp", "remote/channel.cpp", "remote/kept_pipe.cpp", "remote/parameters.cpp", "settings/settings.cpp", "terminal/pseudo_console.cpp" };
const flags = [_][]const u8{ "-std=c++23", "-Wall", "-Wextra", "-Werror", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-DIMGUI_ENABLE_TEST_ENGINE", "-DIMGUI_USE_WCHAR32" };
const linux_flags = [_][]const u8{ "-std=c++23", "-Wall", "-Wextra", "-Werror", "-DIMGUI_USE_WCHAR32" };
const linux_flags_full = [_][]const u8{ "-std=c++23", "-Wall", "-Wextra", "-Werror", "-DIMGUI_ENABLE_TEST_ENGINE", "-DIMGUI_USE_WCHAR32" };
const linux_excluded = [_][]const u8{
    updater,
    asker,
    bridge,
    "nexthost/",
    "nextvoice/",
    "git/askpass_main_linux.cpp",
    "update/update_main_linux.cpp",
    "browser/bridge_main_linux.cpp",
    "platform/linux_smoke_main.cpp",
    "platform/host.cpp",
    "platform/clipboard.cpp",
    "platform/live_texture.cpp",
    "platform/watch.cpp",
    "platform/process.cpp",
    "platform/programs.cpp",
    "platform/crash_report.cpp",
    "platform/crash_writer.cpp",
    "platform/agent_ceiling.cpp",
    "platform/file_hash.cpp",
    "platform/file_types.cpp",
    "platform/guard.cpp",
    "platform/ico.cpp",
    "platform/kept_process.cpp",
    "platform/look_back.cpp",
    "platform/move_files.cpp",
    "platform/piped_program.cpp",
    "platform/processors.cpp",
    "platform/read_picture.cpp",
    "platform/screen_beat.cpp",
    "platform/recorder.cpp",
    "platform/reports.cpp",
    "platform/secret_text.cpp",
    "platform/shortcut.cpp",
    "platform/web.cpp",
    "platform/web_send.cpp",
    "platform/windows_log.cpp",
    "terminal/pseudo_console.cpp",
    "remote/channel.cpp",
    "remote/kept_pipe.cpp",
    "remote/host_link.cpp",
    "ui/emoji_font.cpp",
    "pulls/notice.cpp",
    "git/ssh_vault.cpp",
    "storage/places.cpp",
    "storage/tree.cpp",
    "storage/folders.cpp",
    "update/update.cpp",
    "update/release.cpp",
    "mods/interpreter.cpp",
    "mods/mod_module_linux.cpp",
    "bar/bar_call.cpp",
    "bar/bar_window.cpp",
    "bar/run_bar.cpp",
    "machines/container_linux.cpp",
    "machines/ports_linux.cpp",
};

/// Every .cpp of a folder whose path in it begins with `start` and with none of `others`, in the same order each time so that the
/// cache is of use.
fn sources(b: *std.Build, folder: []const u8, start: []const u8, others: []const []const u8) []const []const u8 {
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
        files.append(b.allocator, path) catch @panic("out of memory");
    }
    std.mem.sort([]const u8, files.items, {}, struct {
        fn before(_: void, left: []const u8, right: []const u8) bool {
            return std.mem.lessThan(u8, left, right);
        }
    }.before);
    return files.items;
}
