"""Retain failed native captures without treating them as accepted evidence."""
import hashlib
import json
from pathlib import Path
import shutil


def preserve_failed_capture(temporary, output, status):
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    # A reused destination must not retain a successful manifest for this run.
    for name in ('capture-manifest.json', 'interaction-manifest.json'):
        (output / name).unlink(missing_ok=True)
    images = {}
    destination = output / 'diagnostics'
    destination.mkdir(exist_ok=True)
    for source in Path(temporary).glob('*.png'):
        shutil.copy2(source, destination / source.name)
        data = source.read_bytes()
        images[source.name] = {'sha256': hashlib.sha256(data).hexdigest(), 'bytes': len(data)}
    (output / 'diagnostic-manifest.json').write_text(json.dumps({
        'result': status, 'diagnostic_only': True, 'pixel_parity_accepted': False,
        'screenshots': images,
    }, indent=2) + '\n', encoding='utf-8')
