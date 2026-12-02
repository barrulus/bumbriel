#!/usr/bin/env python3
"""Run balanced Tracy-disabled comparisons or targeted background Tracy captures."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]


def build_plan(tracy=False, scratch=False, partial=False):
    if partial:
        return [{'background': bg, 'optimized': True, 'retain_scratch': True, 'partial_blur': enabled}
                for bg in ['changing', 'small-updates'] for enabled in [False, True, True, False]]
    if scratch:
        return [{'background': bg, 'optimized': True, 'retain_scratch': enabled}
                for bg in ['changing', 'small-updates'] for enabled in [False, True, True, False]]
    if tracy:
        return [{'background': background, 'optimized': True}
                for background in ['static', 'changing', 'small-updates', 'small-updates', 'changing', 'static']]
    return [{'background': background, 'optimized': optimized}
            for background in ['static', 'changing', 'small-updates']
            for optimized in [False, True, True, False]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--validation-suite', action='store_true')
    mode.add_argument('--tracy-suite', action='store_true')
    mode.add_argument('--scratch-suite', action='store_true')
    mode.add_argument('--partial-blur-suite', action='store_true')
    parser.add_argument('--repeats', type=int, default=1)
    parser.add_argument('--slides', type=int, default=20)
    parser.add_argument('--background-hz', type=float, default=30)
    parser.add_argument('--results', type=Path)
    args, common = parser.parse_known_args()
    controlled = {'--full-blur-cache', '--blur-interior', '--direct-screen-output', '--workload',
                  '--blur', '--background', '--uninstrumented', '--retain-scratch', '--partial-blur'}
    if any(arg.split('=')[0] in controlled for arg in common):
        parser.error('The validation suite controls workload, background and optimization flags itself')
    if args.repeats < 1 or args.slides < 2 or args.slides % 2 or not 1 <= args.background_hz <= 144:
        parser.error('Use positive repeats, even slides >= 2, and background-hz between 1 and 144')
    prefix = 'partial-blur' if args.partial_blur_suite else 'scratch' if args.scratch_suite else 'background-tracy' if args.tracy_suite else 'validation'
    root = (args.results or ROOT / 'profile-results' / time.strftime(prefix + '-%Y%m%d-%H%M%S')).resolve()
    root.mkdir(parents=True, exist_ok=False)
    plan = build_plan(args.tracy_suite, args.scratch_suite, args.partial_blur_suite)
    manifest = {'complete': False, 'tracy': args.tracy_suite, 'runs': []}
    print(f'Validation suite: {root}', flush=True)
    print(f'{len(plan)} runs; results are saved after each run.', flush=True)
    for index, item in enumerate(plan, 1):
        tag = 'optimized' if item['optimized'] else 'baseline'
        if args.scratch_suite:
            tag = 'retained' if item['retain_scratch'] else 'control'
        if args.partial_blur_suite:
            tag = 'partial' if item['partial_blur'] else 'full'
        directory = root / f"{index:02d}-{item['background']}-{tag}"
        command = [sys.executable, str(Path(__file__).with_name('run.py')), *common,
                   *([] if args.tracy_suite else ['--uninstrumented']), '--workload', 'combined', '--background', item['background'],
                   '--background-hz', str(args.background_hz), '--repeats', str(args.repeats),
                   '--slides', str(args.slides), '--results', str(directory)]
        if item['optimized']:
            command += ['--full-blur-cache', '--blur-interior', '--direct-screen-output']
        if item.get('retain_scratch'):
            command += ['--retain-scratch']
        if item.get('partial_blur'):
            command += ['--partial-blur']
        entry = {**item, 'directory': str(directory), 'complete': False}
        manifest['runs'].append(entry)
        (root / 'suite.json').write_text(json.dumps(manifest, indent=2))
        print(f"Run {index}/{len(plan)}: {item['background']} / {tag}", flush=True)
        subprocess.run(command, check=True)
        entry['complete'] = True
        (root / 'suite.json').write_text(json.dumps(manifest, indent=2))
    manifest['complete'] = True
    (root / 'suite.json').write_text(json.dumps(manifest, indent=2))
    print(f'Validation suite complete: {root}/suite.json', flush=True)


if __name__ == '__main__':
    main()
