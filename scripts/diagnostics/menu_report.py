"""Audit an isolated gameplay.py --menu-script run without installing a package."""
import argparse
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', required=True, type=Path)
    parser.add_argument('--recovery', action='store_true')
    parser.add_argument('--actions', type=Path, default=Path(__file__).with_name('menu_actions.txt'))
    args = parser.parse_args()
    root = args.run.resolve()
    summary = json.loads((root / 'summary.json').read_text())
    expected = [line.split()[1] for line in args.actions.read_text().splitlines() if line.strip()]
    events_file = root / 'user/menu-events.txt'
    events = events_file.read_text().splitlines() if events_file.exists() else []
    settings_file = root / 'user/pause-settings.json'
    settings = json.loads(settings_file.read_text()) if settings_file.exists() else []
    screenshots = list((root / 'user/screenshots').rglob('*.png'))
    log = (root / 'user/rpcs3/RPCS3.log').read_text(encoding='utf-8-sig', errors='replace')
    errors = [line for line in log.splitlines() if '·F ' in line or
              'device was lost' in line or 'FXC worker failed' in line]
    repo = Path(__file__).resolve().parents[2]
    shell = ET.parse(repo / 'uwp/app/xaml/shell.xaml')
    source = (repo / 'uwp/app/uwp_xaml.cpp').read_text()
    buttons = [el.attrib['{http://schemas.microsoft.com/winfx/2006/xaml}Name']
               for el in shell.iter() if el.tag.endswith('Button') and
               el.attrib.get('{http://schemas.microsoft.com/winfx/2006/xaml}Name', '').startswith('Pause')]
    binding_audit = {name: bool(re.search(r'(?:on_click\(L"' + name + r'"|find_el<IButtonBase>\(root, L"' + name + r'")', source))
                     for name in buttons}
    runtime_file = root / 'user/menu-runtime.json'
    runtime = json.loads(runtime_file.read_text()) if runtime_file.exists() else {}
    trophies_file = root / 'user/trophies-availability.txt'
    trophies = trophies_file.read_text() if trophies_file.exists() else 'unverified'
    coverage_ok = (root / 'user/save-state-failure.txt').is_file() if args.recovery else bool(settings) and runtime.get('native_ui_refreshes', 0) > 0
    passed = (coverage_ok and not runtime.get('last_hresult') and events == expected and screenshots and not errors and
              summary['process']['exit_code'] == 0 and not summary['process']['timed_out'] and
              not summary.get('failure') and all(binding_audit.values()))
    report = dict(result='PASS' if passed else 'FAIL', recovery=args.recovery, run=str(root),
                  expected_actions=expected, completed_actions=events, settings=settings, runtime_diagnostic=runtime, trophies=trophies,
                  validated_setting_values=sum(s['values'] for s in settings),
                  screenshot_files=[str(p) for p in screenshots], fatal_errors=errors,
                  xaml_button_bindings=binding_audit, installed=False,
                  scope='Windows native core and shared menu callbacks on a private desktop. '
                        'Settings values parsed in isolated configuration; selected settings exercised live. '
                        'XAML button binding audit is static. No Xbox XAML activation or RPCN account operations verified.')
    output = root / 'menu-review.json'
    output.write_text(json.dumps(report, indent=2))
    print(report['result'], output)
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
