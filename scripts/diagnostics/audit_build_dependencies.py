"""Reject old Ninja C++ objects that cannot track project header changes."""
import argparse
import json
from pathlib import Path
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    args = parser.parse_args()
    build = args.build.resolve()
    if not (build / 'build.ninja').is_file():
        print('HEADER_DEPENDENCIES_NOT_APPLICABLE: non-Ninja build')
        return 0
    cache = (build / 'CMakeCache.txt').read_text(encoding='utf-8-sig')
    ninja = re.search(r'^CMAKE_MAKE_PROGRAM:[^=]+=(.+)$', cache, re.M).group(1).strip()
    deps = subprocess.run([ninja, '-C', str(build), '-t', 'deps'], capture_output=True,
                          encoding='utf-8', errors='replace', check=True).stdout
    counts = {}
    for line in deps.splitlines():
        match = re.match(r'(.+\.obj): #deps (\d+),', line)
        if match:
            counts[str((build / match[1]).resolve()).casefold()] = int(match[2])
    commands = json.loads((build / 'compile_commands.json').read_text(encoding='utf-8-sig'))
    stale, checked = [], 0
    for command in commands:
        output = Path(command.get('output', ''))
        if not output.is_absolute():
            output = Path(command['directory']) / output
        output = output.resolve()
        if not output.is_relative_to(build) or not output.is_file():
            continue
        relative = output.relative_to(build).as_posix()
        if not relative.startswith(('rpcs3/', 'Utilities/', 'uwp_app/')):
            continue
        source = Path(command['file'])
        if source.suffix not in ('.cpp', '.cxx') or not source.is_file():
            continue
        text = source.read_text(encoding='utf-8-sig', errors='replace')
        # SDK-only probes can legitimately have no project dependencies. Optional
        # platform translation units may also compile to an empty object.
        if not re.search(r'^\s*#\s*include\s*(?:"|<(?:util|Utilities|Emu)/)', text, re.M):
            continue
        first = re.search(r'^\s*#\s*(\w+)\s+(\w+)', text, re.M)
        if first and first[1] == 'ifdef' and first[2].startswith('HAVE_') and first[2] not in command['command']:
            continue
        checked += 1
        if not counts.get(str(output).casefold()):
            stale.append(dict(object=str(output), source=str(source)))
    report = dict(result='FAIL' if stale else 'PASS', checked_objects=checked,
                  stale_objects=stale, scope='Header dependency tracking; not a substitute for completing the build')
    (build / 'header-dependencies-review.json').write_text(json.dumps(report, indent=2))
    print('HEADER_DEPENDENCIES_' + report['result'] + ': ' + str(checked) + ' C++ objects; ' + str(len(stale)) + ' stale')
    return 1 if stale else 0


if __name__ == '__main__':
    raise SystemExit(main())
