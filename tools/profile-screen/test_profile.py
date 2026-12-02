"""Regression coverage for phase accounting and the harness IPC contract."""
import importlib.util
import json
from pathlib import Path
import socket
import tempfile
import threading
import unittest

HERE = Path(__file__).resolve().parent


def load(name):
    spec = importlib.util.spec_from_file_location(name, HERE / f'{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


run = load('run')
export = load('export')
native = load('native_summary')
suite = load('validation_suite')


class ProfileTest(unittest.TestCase):
    def test_workspace_endpoint_detects_input_interference(self):
        record = {'phase': '1/vibrance',
                  'outputs_before': [{'name': 'eDP-1', 'active_workspace': 'eDP-1:2'}],
                  'outputs_after': [{'name': 'eDP-1', 'active_workspace': 'eDP-1:2'}]}
        native.validate_workspace_endpoints(record)
        record['outputs_after'][0]['active_workspace'] = 'eDP-1:1'
        with self.assertRaisesRegex(ValueError, 'input interference'):
            native.validate_workspace_endpoints(record)

    def test_partial_suite_keeps_retention_enabled(self):
        plan = suite.build_plan(partial=True)
        self.assertEqual(len(plan), 8)
        self.assertTrue(all(r['optimized'] and r['retain_scratch'] for r in plan))
        for background in ['changing', 'small-updates']:
            self.assertEqual([r['partial_blur'] for r in plan if r['background'] == background],
                             [False, True, True, False])

    def test_scratch_suite_isolates_retention(self):
        plan = suite.build_plan(scratch=True)
        self.assertEqual(len(plan), 8)
        self.assertTrue(all(r['optimized'] for r in plan))
        for background in ['changing', 'small-updates']:
            self.assertEqual([r['retain_scratch'] for r in plan if r['background'] == background],
                             [False, True, True, False])

    def test_tracy_suite_reverses_background_order(self):
        plan = suite.build_plan(tracy=True)
        self.assertEqual([r['background'] for r in plan],
                         ['static', 'changing', 'small-updates', 'small-updates', 'changing', 'static'])
        self.assertTrue(all(r['optimized'] for r in plan))

    def test_validation_suite_balances_each_background(self):
        plan = suite.build_plan()
        self.assertEqual(len(plan), 12)
        for background in ['static', 'changing', 'small-updates']:
            self.assertEqual([r['optimized'] for r in plan if r['background'] == background],
                             [False, True, True, False])

    def test_native_presentation_excludes_idle_gaps(self):
        samples = [{'presented': True, 'when_ns': t, 'received_ns': t, 'sequence': seq}
                   for t, seq in [(100_000_000, 1), (107_000_000, 2), (121_000_000, 4),
                                  (650_000_000, 80), (657_000_000, 81)]]
        result = native.presentation_summary(samples, [(50_000_000, 400_000_000),
                                                       (600_000_000, 950_000_000)])
        self.assertEqual(result['sampled_intervals'], 3)
        self.assertEqual(result['vblank_steps'], {1: 2, 2: 1})
        self.assertEqual(result['two_or_more_vblank_intervals'], 1)
        self.assertAlmostEqual(result['mean_interval_ms'], 28 / 3)

    def test_native_presentation_rejects_unaligned_clock(self):
        with self.assertRaisesRegex(ValueError, 'clock'):
            native.presentation_summary([{'presented': True, 'when_ns': 1, 'received_ns': 2_000_000_000,
                                          'sequence': 1}], [(0, 100)])

    def test_workloads_vary_blur_and_opacity_independently(self):
        import tomllib
        expected = {'baseline': (False, 1.0), 'transparency': (False, 0.85),
                    'blur': (True, 1.0), 'combined': (True, 0.85)}
        for workload, (blur, opacity) in expected.items():
            with self.subTest(workload=workload):
                config = tomllib.loads(run.config_text('eDP-1', '1920x1080@144', workload))
                self.assertEqual(config['appearance']['blur']['enabled'], blur)
                self.assertEqual(config['window_rule'], [{'opacity': opacity, 'blur': blur}])
                self.assertEqual(config['appearance']['blur']['passes'], 2)

    def test_marker_request_includes_optional_args_and_propagates_errors(self):
        with tempfile.TemporaryDirectory() as directory:
            path = str(Path(directory) / 'ipc')
            with socket.socket(socket.AF_UNIX) as server:
                server.bind(path)
                server.listen()
                requests = []

                def respond():
                    for reply in ({'ok': {'connected': True}}, {'err': 'disconnected'}):
                        with server.accept()[0] as peer:
                            with peer.makefile('rb') as stream:
                                requests.append(json.loads(stream.readline()))
                            peer.sendall((json.dumps(reply) + '\n').encode())

                thread = threading.Thread(target=respond)
                thread.start()
                self.assertTrue(run.ipc(path, 'profile-mark')['connected'])
                with self.assertRaisesRegex(RuntimeError, 'disconnected'):
                    run.ipc(path, 'profile-mark', args=['BEGIN 1/off'])
                thread.join(timeout=2)
                self.assertEqual(requests[0], {'cmd': 'profile-mark', 'args': []})
                self.assertEqual(requests[1]['args'], ['BEGIN 1/off'])

    def test_summary_excludes_warmup_and_boundary_crossing_events(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'messages.tsv').write_text('MessageName\ttotal_ns\nWARMUP 1/off\t0\nBEGIN 1/off\t100\nEND 1/off\t200\n')
            (root / 'cpu-events.tsv').write_text('name\tns_since_start\texec_time_ns\ncopy\t10\t5\ncopy\t110\t20\ncopy\t190\t20\n')
            (root / 'gpu-events.tsv').write_text('name\tTime from start of program\tGPU execution time\ncopy\t110\t30\ncopy\t120\t-1\n')
            self.assertEqual(len(export.summarize(root)), 2)
            self.assertIn('1/off,cpu,copy,1,', (root / 'zone-summary.csv').read_text())
            self.assertIn('1/off,gpu,copy,1,', (root / 'zone-summary.csv').read_text())

    def test_gpu_validation_accepts_either_effect_path_but_requires_the_draw(self):
        phases = [(0, 100, '1/passthrough')]
        base = {('1/passthrough', 'gpu', name): [1.0]
                for name in ['fx_render_pass', 'effect draw']}
        for path in ['in-place source copy', 'screen effect direct output']:
            groups = {**base, ('1/passthrough', 'gpu', path): [1.0]}
            export.validate_gpu_zones(groups, phases)
            del groups[('1/passthrough', 'gpu', 'effect draw')]
            with self.assertRaisesRegex(ValueError, 'effect draw'):
                export.validate_gpu_zones(groups, phases)
        with self.assertRaisesRegex(ValueError, 'screen-effect path'):
            export.validate_gpu_zones(base, phases)

    def test_multiline_tracy_zone_text(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'zones.tsv'
            path.write_text('name\tns_since_start\texec_time_ns\tvalue\n'
                            'draw\t100\t10\tfirst line\nsecond line\n'
                            'copy\t120\t20\tlast\n')
            rows = list(export.read_rows(path))
            self.assertEqual(len(rows), 2)
            self.assertEqual(rows[0]['value'], 'first line\nsecond line')
            self.assertEqual(rows[1]['exec_time_ns'], '20')

    def test_incomplete_capture_rejected(self):
        with self.assertRaisesRegex(ValueError, 'incomplete'):
            export.phase_intervals([{'MessageName': 'BEGIN 1/off', 'total_ns': '100'}])

    def test_native_run_rejects_terminal_window(self):
        from unittest.mock import patch
        with patch.object(run.os, 'geteuid', return_value=1000), patch.object(run.sys.stdin, 'isatty', return_value=False):
            with self.assertRaisesRegex(RuntimeError, 'Linux VT'):
                run.native_preflight()


if __name__ == '__main__':
    unittest.main()
