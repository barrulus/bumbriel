#!/usr/bin/env python3
"""Launch an isolated compositor from a Linux VT and capture screen-effect costs."""
import argparse
import atexit
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
ASSETS = Path(__file__).resolve().parent / 'shaders'
CASES = ('off', 'passthrough', 'contrast', 'vibrance')


def ipc(path, cmd, **fields):
    if cmd == 'profile-mark':
        fields.setdefault('args', [])
    with socket.socket(socket.AF_UNIX) as connection:
        connection.settimeout(10)
        connection.connect(str(path))
        connection.sendall((json.dumps({'cmd': cmd, **fields}) + '\n').encode())
        with connection.makefile('rb') as stream:
            reply = json.loads(stream.readline())
    if 'err' in reply:
        raise RuntimeError(f'{cmd}: {reply["err"]}')
    return reply['ok']


def wait_for(check, description, processes=(), timeout=30):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if any(p.poll() is not None for p in processes):
            raise RuntimeError(f'Process exited while waiting for {description}; see logs')
        value = check()
        if value:
            return value
        time.sleep(.05)
    raise RuntimeError(f'Timed out waiting for {description}')


def stop(process, sig=signal.SIGTERM):
    if process is not None and process.poll() is None:
        process.send_signal(sig)
        try:
            process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise RuntimeError('Process required SIGKILL; capture may be incomplete')


def process_snapshot(pid):
    """Count DRM clients once, even when multiple FDs refer to the same client."""
    clients = {}
    for path in Path(f'/proc/{pid}/fdinfo').glob('*'):
        try:
            fields = dict(line.split(':', 1) for line in path.read_text().splitlines() if ':' in line)
        except (OSError, ValueError):
            continue
        if 'drm-client-id' not in fields:
            continue
        key = fields.get('drm-pdev', '') + ':' + fields['drm-client-id']
        clients[key] = {k: int(v.split()[0]) for k, v in fields.items()
                        if k.startswith('drm-engine-') and not k.startswith('drm-engine-capacity-')}
    stat = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
    return {'monotonic_ns': time.monotonic_ns(), 'cpu_ticks': int(stat[11]) + int(stat[12]),
            'drm_clients': clients}


def native_preflight():
    if os.geteuid() == 0:
        raise RuntimeError('Run as your normal user from a logged-in VT, not sudo.')
    if not sys.stdin.isatty() or not re.fullmatch(r'/dev/tty[0-9]+', os.ttyname(0)):
        raise RuntimeError('Native measurement requires a Linux VT (Ctrl+Alt+F3), not a terminal window.')
    if os.environ.get('WAYLAND_DISPLAY') or os.environ.get('DISPLAY'):
        raise RuntimeError('Log out of the desktop and log in directly on the VT first.')
    competing = []
    for process in Path('/proc').glob('[0-9]*'):
        try:
            name = (process / 'comm').read_text().strip()
            if name in {'umbriel', 'Hyprland', 'sway', 'kwin_wayland', 'gnome-shell', 'Xorg', 'weston'}:
                competing.append(f'{process.name}:{name}')
        except OSError:
            pass
    if competing:
        raise RuntimeError('Stop the graphical session/display manager before measuring: ' + ', '.join(competing))


WORKLOADS = {
    "baseline": (False, 1.0),
    "transparency": (False, 0.85),
    "blur": (True, 1.0),
    "combined": (True, 0.85),
}


def config_text(output, mode, workload):
    blur, opacity = WORKLOADS[workload]
    text = f'''[general]
autostart = []
show_cheatsheet = false
xwayland = false
[output.{json.dumps(output)}]
mode = {json.dumps(mode)}
scale = 1
workspaces = 2
vrr = "disabled"
tearing = false
direct_scanout = false
hdr = "off"
color_profile = "none"
[layout]
mode = "dwindle"
gap = 6
[appearance]
border_width = 2
corner_radius = 10
[appearance.shadow]
enabled = false
[appearance.blur]
enabled = {str(blur).lower()}
optimized = true
radius = 3
passes = 2
[animation.windows_in]
enabled = false
[animation.windows_out]
enabled = false
[animation.windows_move]
enabled = false
[animation.windows_opacity]
enabled = false
[animation.workspaces]
style = "slide"
duration_ms = 450
curve = "0.25,0.05,0.5,1.0"
[keybinds]
"Mod+Escape" = "session-quit skip-confirmation"
'''
    for case in CASES[1:]:
        text += f'\n[effects.preset.{case}]\nkind = "screen"\nshader = "{case}.glsl"\n'
    text += f'\n[[window_rule]]\nopacity = {opacity}\nblur = {str(blur).lower()}\n'
    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path)
    parser.add_argument('--uninstrumented', action='store_true', help='Use the Tracy-disabled validation build and lightweight presentation samples')
    parser.add_argument('--output', default='eDP-1')
    parser.add_argument('--mode', default='1920x1080@144')
    parser.add_argument('--results', type=Path)
    parser.add_argument('--render-node', type=Path, help='Explicit DRM render node, also usable in headless smoke mode')
    parser.add_argument('--expect-renderer', default='Intel', help='Required substring in native GL renderer name')
    parser.add_argument('--ignore-pci', action='append', default=[], help='Exclude a GPU by PCI address, e.g. 0000:01:00.0')
    parser.add_argument('--background', choices=['static', 'changing', 'small-updates'], default='static')
    parser.add_argument('--background-hz', type=float, default=30, help='Maximum background update rate (default: 30)')
    parser.add_argument('--repeats', type=int, default=3)
    parser.add_argument('--slides', type=int, default=20)
    workload_group = parser.add_mutually_exclusive_group()
    workload_group.add_argument('--workload', choices=WORKLOADS, default='baseline',
                                help='Independent blur/opacity controls (default: baseline)')
    workload_group.add_argument('--blur', action='store_true',
                                help='Legacy alias for --workload combined (blur AND 0.85 opacity)')
    parser.add_argument('--direct-screen-output', action='store_true',
                        help='Experiment: draw eligible SDR screen effects straight to output')
    parser.add_argument('--blur-interior', action='store_true',
                        help='Experiment: simplify cached blur interiors; requires --full-blur-cache')
    parser.add_argument('--partial-blur', action='store_true', help='Use damage-limited blur cache updates')
    parser.add_argument('--retain-scratch', action='store_true', help='Experiment: retain scratch buffers for eight idle frames')
    parser.add_argument('--full-blur-cache', action='store_true', help='Experiment: cache the final blur upsample')
    parser.add_argument('--smoke-headless', action='store_true', help='Validate orchestration only; NOT a GPU benchmark')
    args = parser.parse_args()
    args.build_dir = args.build_dir or ROOT / ("build-validation" if args.uninstrumented else "build-profile")
    workload = "combined" if args.blur else args.workload
    if args.blur_interior and not args.full_blur_cache:
        parser.error("--blur-interior requires --full-blur-cache")
    if not 1 <= args.background_hz <= 144:
        parser.error("background-hz must be between 1 and 144")
    if args.repeats < 1 or args.slides < 2 or args.slides % 2:
        parser.error('repeats must be positive; slides must be a positive even number >= 2')
    if not re.fullmatch(r'\d+x\d+@\d+(?:\.\d+)?', args.mode):
        parser.error('mode must be WIDTHxHEIGHT@HZ')
    if not args.smoke_headless:
        native_preflight()
    binary = args.build_dir.resolve() / 'umbriel'
    client = args.build_dir.resolve() / 'tests/fractional-client'
    capture = shutil.which('tracy-capture')
    if not binary.is_file() or not client.is_file() or (not args.uninstrumented and not capture):
        recipe = 'validate-screen-build' if args.uninstrumented else 'profile-screen-build'
        raise RuntimeError(f'Build first: nix develop .#profile --command just {recipe}')
    if not args.uninstrumented:
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 8086))  # Never attach the collector to somebody else's Tracy client.
    results = (args.results or ROOT / 'profile-results' / time.strftime('%Y%m%d-%H%M%S')).resolve()
    results.mkdir(parents=True, exist_ok=False)
    for shader in ASSETS.glob('*.glsl'):
        shutil.copyfile(shader, results / shader.name)
    output = 'HEADLESS-1' if args.smoke_headless else args.output
    config = results / 'config.toml'
    text = config_text(output, args.mode, workload)
    if args.ignore_pci:
        text += '\n[drm]\nignored_pci_addresses = ' + json.dumps(args.ignore_pci) + '\n'
    config.write_text(text)
    # A private runtime directory isolates sockets, config watchers, and app state.
    runtime_parent = os.environ.get('XDG_RUNTIME_DIR', '/tmp')
    runtime = Path(tempfile.mkdtemp(prefix='umbriel-profile-', dir=runtime_parent))
    atexit.register(shutil.rmtree, runtime, ignore_errors=True)
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('WLR_', 'UMBRIEL_', 'TRACY_', 'DINIT_', 'LISTEN_'))
           and k not in {'WAYLAND_DISPLAY', 'WAYLAND_SOCKET', 'DISPLAY', 'DBUS_SESSION_BUS_ADDRESS',
                         'NOTIFY_SOCKET', 'SYSTEMD_EXEC_PID', 'INVOCATION_ID'}}
    env.update(XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(results / 'cache'),
               XDG_CONFIG_HOME=str(results / 'config'), XDG_STATE_HOME=str(results / 'state'), TRACY_PORT='8086')
    env['UMBRIEL_PARTIAL_BLUR_UPDATES'] = '1' if args.partial_blur else '0'
    env['UMBRIEL_EXPERIMENT_RETAIN_SCRATCH'] = '1' if args.retain_scratch else '0'
    if args.direct_screen_output:
        env['UMBRIEL_EXPERIMENT_DIRECT_SCREEN_OUTPUT'] = '1'
    if args.blur_interior:
        env['UMBRIEL_EXPERIMENT_BLUR_INTERIOR'] = '1'
    if args.full_blur_cache:
        env['UMBRIEL_EXPERIMENT_FULL_BLUR_CACHE'] = '1'
    if args.smoke_headless:
        env.update(WLR_BACKENDS='headless', WLR_HEADLESS_OUTPUTS='1')
        if not args.render_node:
            env.update(WLR_RENDERER_FORCE_SOFTWARE='1', LIBGL_ALWAYS_SOFTWARE='1')
    else:
        env['WLR_BACKENDS'] = 'drm,libinput'
    if args.render_node:
        env['WLR_RENDER_DRM_DEVICE'] = str(args.render_node.resolve())
    validation = subprocess.run([str(binary), 'config', 'validate', '-c', str(config)], env=env,
                                text=True, capture_output=True)
    (results / 'validation.log').write_text(validation.stdout + validation.stderr)
    if validation.returncode:
        raise RuntimeError(f'Invalid benchmark configuration; see {results}/validation.log')
    metadata = {'git_revision': subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
                'partial_blur': args.partial_blur, 'retain_scratch': args.retain_scratch, 'direct_screen_output': args.direct_screen_output, 'blur_interior': args.blur_interior, 'full_blur_cache': args.full_blur_cache,
                'workload': workload, 'blur_enabled': WORKLOADS[workload][0],
                'window_opacity': WORKLOADS[workload][1],
                'uninstrumented': args.uninstrumented, 'background': args.background, 'background_hz': args.background_hz,
                'kernel': os.uname().release, 'argv': sys.argv, 'smoke_only': args.smoke_headless,
                'binary_sha256': hashlib.sha256(binary.read_bytes()).hexdigest(),
                'clock_ticks_per_second': os.sysconf('SC_CLK_TCK'),
                'shaders': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in results.glob('*.glsl')}}
    (results / 'source.diff').write_bytes(subprocess.check_output(['git', 'diff', 'HEAD'], cwd=ROOT))
    compositor = collector = background = background_log = None
    clients = []
    records = []
    markers = []

    def mark(label):
        markers.append({'label': label, 'monotonic_ns': time.monotonic_ns()})
        if not args.uninstrumented:
            ipc(path, 'profile-mark', args=[label])

    path = None
    success = False
    print(f'Results: {results}', flush=True)
    try:
        with (results / 'compositor.log').open('w') as log:
            compositor = subprocess.Popen([str(binary), '-c', str(config)], env=env, stdout=log, stderr=log)
        def socket_path():
            return next(iter(runtime.glob('umbriel-wayland-*.sock')), None)
        path = wait_for(socket_path, 'compositor socket', [compositor])
        env['WAYLAND_DISPLAY'] = path.name.removeprefix('umbriel-').removesuffix('.sock')
        env['UMBRIEL_SOCKET'] = str(path)
        renderer_lines = [line for line in (results / 'compositor.log').read_text().splitlines()
                          if 'fx_renderer.c' in line and 'GL renderer:' in line]
        metadata['renderer'] = renderer_lines
        if not args.smoke_headless and not any(args.expect_renderer in line for line in renderer_lines):
            raise RuntimeError('Unexpected GPU renderer; check compositor.log or set --expect-renderer explicitly')
        outputs = ipc(path, 'outputs')
        enabled = [o for o in outputs if o['enabled']]
        (results / 'outputs.json').write_text(json.dumps(outputs, indent=2))
        if len(enabled) != 1 or enabled[0]['name'] != output:
            raise RuntimeError('Use exactly one connected/enabled output for this benchmark; see outputs.json')
        (results / 'outputs.json').write_text(json.dumps(outputs, indent=2))
        if not args.smoke_headless:
            width, height, hz = map(float, re.split('[x@]', args.mode))
            current = next(m for m in enabled[0]['modes'] if m['current'])
            if current['width'] != width or current['height'] != height or abs(current['refresh_mhz'] / 1000 - hz) > .1:
                raise RuntimeError('Requested mode was not applied; refusing a misleading comparison')
        if args.uninstrumented:
            probe = ipc(path, 'presentation-samples', args=['start'])
            ipc(path, 'presentation-samples', args=['stop'])
            if probe['tracy_enabled']:
                raise RuntimeError('--uninstrumented requires a binary built with Tracy disabled')
        else:
            ipc(path, 'profile-mark')  # Fail early when the binary has no Tracy instrumentation.
        if args.background != 'static':
            from background import Background
            background_log = (results / 'background.log').open('w')
            background = Background(args.build_dir.resolve() / 'tests/layer-client', output,
                                    args.background, args.background_hz, env, background_log)
            clients.append(background.process)
            wait_for(background.check, 'controlled background', [compositor, background.process])
        for workspace in (1, 2):
            ipc(path, 'action', action='workspace-switch', workspace=workspace, output=output)
            for index in range(2):
                title = f'profile-{workspace}-{index}'
                with (results / f'{title}.log').open('w') as log:
                    clients.append(subprocess.Popen([str(client), title, '900', '900'], env=env, stdout=log, stderr=log))
                wait_for(lambda: any(w['title'] == title for w in ipc(path, 'windows')),
                         title, [compositor, clients[-1]])
            time.sleep(.6)
        ipc(path, 'settle')
        metadata['windows'] = ipc(path, 'windows')
        metadata['color'] = ipc(path, 'color')
        if not args.uninstrumented:
            with (results / 'capture.log').open('w') as log:
                collector = subprocess.Popen([capture, '-a', '127.0.0.1', '-p', '8086', '-o', str(results / 'screen.tracy'), '-f'],
                                             stdout=log, stderr=log)
            wait_for(lambda: ipc(path, 'profile-mark')['connected'], 'Tracy connection', [compositor, collector])
        for repeat in range(args.repeats):
            order = CASES if repeat % 2 == 0 else tuple(reversed(CASES))
            for case in order:
                label = f'{repeat + 1}/{case}'
                ipc(path, 'action', action='effect-screen-set', effect=case, output=output)
                ipc(path, 'settle')
                effect_state = ipc(path, 'effects')
                if case != 'off' and not any(p['name'] == case and p['state'] == 'compiled' for p in effect_state['presets']):
                    raise RuntimeError(f'{case} did not compile')
                # Warm shader compilation, buffer allocation, caches, and both workspaces.
                mark(f'WARMUP {label}')
                for target in (1, 2) * 2:
                    ipc(path, 'action', action='workspace-switch', workspace=target, output=output)
                    time.sleep(.55)
                ipc(path, 'settle')
                if args.uninstrumented:
                    ipc(path, 'presentation-samples', args=['start'])
                mark(f'BEGIN {label}')
                if background is not None:
                    background.check()
                background_before = background.updates if background else 0
                before = process_snapshot(compositor.pid)
                before_outputs = ipc(path, 'outputs')
                for slide in range(args.slides):
                    if (collector is not None and collector.poll() is not None) or any(p.poll() is not None for p in clients):
                        raise RuntimeError('Collector or fixture exited during measurement')
                    if background is not None:
                        background.check()
                    mark(f'SLIDE {label}/{slide + 1}')
                    ipc(path, 'action', action='workspace-switch', workspace=1 + slide % 2, output=output)
                    time.sleep(.55)
                ipc(path, 'settle')
                after = process_snapshot(compositor.pid)
                after_outputs = ipc(path, 'outputs')
                mark(f'END {label}')
                records.append({'phase': label, 'slides': args.slides, 'before': before, 'after': after,
                                'outputs_before': before_outputs, 'outputs_after': after_outputs,
                                'background_updates': (background.updates - background_before) if background else 0})
                if args.uninstrumented:
                    records[-1]['presentation'] = ipc(path, 'presentation-samples', args=['stop'])
                (results / 'markers.json').write_text(json.dumps(markers, indent=2))
                (results / 'phases.json').write_text(json.dumps(records, indent=2))
                from native_summary import validate_workspace_endpoints
                validate_workspace_endpoints(records[-1])
                print(f'Captured {label}', flush=True)
        # A static scene can otherwise leave the last queries uncollected.
        # Request later frames outside the measurement interval; never glFinish.
        for _ in range(2):
            time.sleep(.2)
            ipc(path, 'settle')
        time.sleep(.2)
        stop(collector, signal.SIGINT)
        if not args.uninstrumented and (collector.returncode != 0 or not (results / 'screen.tracy').is_file()):
            raise RuntimeError('Tracy did not finalize successfully; see capture.log')
        success = True
    finally:
        if background is not None:
            background.stopping.set()
        cleanup_errors = []
        for child, sig in [(collector, signal.SIGINT), *((p, signal.SIGTERM) for p in clients),
                           (compositor, signal.SIGTERM)]:
            try:
                stop(child, sig)
            except RuntimeError as error:
                cleanup_errors.append(str(error))
        if background is not None:
            background.thread.join(timeout=2)
            if background.thread.is_alive():
                cleanup_errors.append('Background controller did not stop')
            if background.error:
                cleanup_errors.append(background.error)
        if background_log is not None:
            background_log.close()
        metadata['cleanup_errors'] = cleanup_errors
        metadata['capture_complete'] = success and not cleanup_errors
        metadata['complete'] = False
        (results / 'metadata.json').write_text(json.dumps(metadata, indent=2))
        shutil.rmtree(runtime)
    if cleanup_errors:
        raise RuntimeError('; '.join(cleanup_errors))
    if args.uninstrumented:
        from native_summary import summarize
        summarize(results)
        print(f'Counter and presentation capture complete: {results}/native-summary.json', flush=True)
    else:
        print(f'Capture complete: {results}/screen.tracy', flush=True)
        subprocess.run([sys.executable, str(Path(__file__).with_name('export.py')), str(results)], check=True)
    metadata['complete'] = True
    (results / 'metadata.json').write_text(json.dumps(metadata, indent=2))
    print('Headless smoke only; these are NOT hardware performance results.' if args.smoke_headless
          else 'Inspect native-summary.json for counters and presentation intervals.' if args.uninstrumented
          else 'Inspect BEGIN/END phase messages, GPU zones, and per-output presentation plots in Tracy.')


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError, KeyboardInterrupt) as error:
        print(f'profile-screen: {error}', file=sys.stderr)
        sys.exit(1)
