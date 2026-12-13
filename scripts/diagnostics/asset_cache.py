"""Immutable extracted assets; each test receives private writable copies."""
import hashlib
import json
from pathlib import Path
import shutil
import uuid


def sha256(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def inventory(root):
    return {p.relative_to(root).as_posix(): sha256(p)
            for p in sorted(root.rglob('*')) if p.is_file() and p != root / 'manifest.json'}


def entry(cache, kind, digest):
    if kind not in ('firmware', 'game') or len(digest) != 64 or any(c not in '0123456789abcdef' for c in digest):
        raise ValueError('Invalid asset identity')
    return Path(cache) / kind / digest


def restore(cache, kind, digest, user):
    source = entry(cache, kind, digest)
    manifest = source / 'manifest.json'
    if not manifest.exists():
        return False
    metadata = json.loads(manifest.read_text())
    if metadata.get('schema') != 1 or metadata.get('source_sha256') != digest or metadata.get('files') != inventory(source):
        raise RuntimeError('Extracted asset cache is invalid: ' + str(source))
    shutil.copytree(source / 'user', user, dirs_exist_ok=True)
    return True


def publish(cache, kind, digest, user):
    """Publish only completed extraction, never profiles, saves, RAPs or shaders."""
    user = Path(user)
    if kind == 'firmware':
        if not (user / 'firmware.ready').is_file() or not (user / 'rpcs3/dev_flash').is_dir():
            return False
        paths = ['firmware.ready', 'rpcs3/dev_flash']
    else:
        title = user / 'title.txt'
        if not title.is_file():
            return False
        title_id = title.read_text().splitlines()[0]
        if len(title_id) != 9 or not title_id.isalnum():
            return False
        game = 'rpcs3/dev_hdd0/game/' + title_id
        if not (user / game / 'USRDIR/EBOOT.BIN').is_file():
            return False
        paths = [game]
    target = entry(cache, kind, digest)
    if target.exists():
        return False
    target.parent.mkdir(parents=True, exist_ok=True)
    temp = target.with_name(target.name + '.partial-' + uuid.uuid4().hex)
    try:
        for name in paths:
            source, destination = user / name, temp / 'user' / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            if source.is_dir():
                shutil.copytree(source, destination)
            else:
                shutil.copy2(source, destination)
        (temp / 'manifest.json').write_text(json.dumps(dict(schema=1, source_sha256=digest, files=inventory(temp)), indent=2))
        temp.rename(target)
    finally:
        if temp.exists():
            shutil.rmtree(temp)
    return True
