"""Reproduce typing reference rasters from original pinned paint/ease/quality code."""
from pathlib import Path
import argparse
import hashlib
import io
import json
import os
import re
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PIN = 'bf4f714036f21c750d535dab199c811b3f9bfdd4'
UI_PIN = 'caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
TARGET = ROOT / 'client/src/app_desktop/native_typing_reference_cases.h'


def block(text, marker):
    start = text.index(marker)
    left = text.index('{', start)
    depth = 0
    for index in range(left, len(text)):
        depth += (text[index] == '{') - (text[index] == '}')
        if not depth:
            end = index + 1
            if text[end:end+1] == ';':
                end += 1
            return text[start:end]
    raise AssertionError('unclosed original code block: ' + marker)


def original_inputs(reference, ui):
    files = {}
    for repo, pin, paths, prefix in [
        (reference, PIN, ['Telegram/SourceFiles/ui/effects/send_action_animations.cpp',
            'Telegram/SourceFiles/history/view/history_view_send_action.cpp', 'Telegram/SourceFiles/history/history.cpp',
            'Telegram/SourceFiles/dialogs/dialogs.style', 'Telegram/SourceFiles/ui/chat/chat.style',
            'Telegram/Resources/langs/lang.strings', 'Telegram/Resources/day-blue.tdesktop-theme',
            'Telegram/Resources/night.tdesktop-theme', 'Telegram/Resources/night-green.tdesktop-theme'], 'tdesktop'),
        (ui, UI_PIN, ['ui/effects/animation_value.cpp', 'ui/painter.h',
            'ui/widgets/widgets.style', 'ui/colors.palette', 'ui/basic.style'], 'lib_ui')]:
        assert subprocess.check_output(['git', '-C', str(repo), 'rev-parse', 'HEAD'], text=True).strip() == pin
        for path in paths:
            data = subprocess.check_output(['git', '-C', str(repo), 'show', pin+':'+path])
            if path.endswith('.tdesktop-theme'):
                assert (repo/path).read_bytes() == data, path
                expected = ''
            else:
                expected = data.decode('utf-8-sig').replace('\r\n', '\n')
                assert (repo/path).read_text(encoding='utf-8-sig') == expected, path
            files[prefix+'/'+path] = dict(sha256=hashlib.sha256(data).hexdigest(), text=expected, data=data)
    return files


def prepare(reference, ui, folder):
    files = original_inputs(reference, ui)
    action = files['tdesktop/Telegram/SourceFiles/ui/effects/send_action_animations.cpp']['text']
    ease = files['lib_ui/ui/effects/animation_value.cpp']['text']
    painter = files['lib_ui/ui/painter.h']['text']
    styles = files['lib_ui/ui/widgets/widgets.style']['text']
    expiry = files['tdesktop/Telegram/SourceFiles/history/view/history_view_send_action.cpp']['text']
    assert 'kStatusShowClientsideTyping = 6 * crl::time(1000)' in expiry
    assert '_sendActionPainter.clear(from);' in block(files['tdesktop/Telegram/SourceFiles/history/history.cpp']['text'], 'void History::newItemAdded(')
    basic = files['lib_ui/ui/basic.style']['text']
    assert 'normalFont: font(fsize);' in basic and re.search(r'^fsize:\s*13px;', basic, re.M)
    parse_palette = lambda text: dict(re.findall(r'^([A-Za-z]\w*):\s*(#[0-9a-fA-F]+|\w+)\s*;', text, re.M))
    base_palette = parse_palette(files['lib_ui/ui/colors.palette']['text'])
    colors, header_colors = [], []
    for theme in [None, 'day-blue.tdesktop-theme', 'night.tdesktop-theme', 'night-green.tdesktop-theme']:
        palette = dict(base_palette)
        if theme:
            with zipfile.ZipFile(io.BytesIO(files['tdesktop/Telegram/Resources/'+theme]['data'])) as archive:
                palette.update(parse_palette(archive.read('colors.tdesktop-theme').decode('utf-8-sig')))
        def resolve(key):
            seen = set()
            while not key.startswith('#'):
                assert key not in seen, key
                seen.add(key)
                key = palette[key]
            return key
        colors.append([resolve(key) for key in ['dialogsTextFgService', 'dialogsTextFgServiceOver', 'dialogsTextFgServiceActive']])
        header_colors.append(resolve('windowActiveTextFg'))
    product_colors = block((ROOT/'client/src/app_desktop/design_tokens.h').read_text(), 'inline QColor native_dialog_typing_color(')
    assert re.findall(r'"(#[0-9a-fA-F]{6})"', product_colors) == sum(colors, []), 'sidebar typing palette differs from original'
    values = {}
    names = ['Duration', 'HalfPeriod', 'DeltaTime', 'Delta', 'LargeNumerator', 'SmallNumerator', 'Denominator']
    for name in names:
        match = re.search(r'^historySendActionTyping'+name+r':\s*([\d.]+)(?:px)?;', styles, re.M)
        assert match, name
        values[name] = match[1]
    point = re.search(r'^historySendActionTypingPosition:\s*point\((-?\d+)px,\s*(-?\d+)px\);', styles, re.M)
    assert point
    fingerprints = {key: value['sha256'] for key, value in files.items()}
    for path in ['scripts/validate_desktop_native_typing.py', 'scripts/native_typing_renderer/export.cpp', 'scripts/native_typing_renderer/CMakeLists.txt']:
        fingerprints[path] = hashlib.sha256((ROOT/path).read_bytes()).hexdigest()
    fingerprint = hashlib.sha256(json.dumps(fingerprints, sort_keys=True).encode()).hexdigest()
    style_code = ['namespace st {']
    for name in names:
        style_code.append(f'inline constexpr {"double" if name=="Denominator" else "int"} historySendActionTyping{name} = {values[name]};')
    style_code += [f'inline const QPoint historySendActionTypingPosition({point[1]}, {point[2]});', '}',
        f'inline constexpr auto kTypingSourceFingerprint = "{fingerprint}";']
    style_code += ['inline const char* const kTypingSourceColors[4][3] = {'+
        ','.join('{'+','.join(json.dumps(color) for color in row)+'}' for row in colors)+'};',
        'inline const char* const kTypingSourceHeaderColors[4] = {'+','.join(json.dumps(color) for color in header_colors)+'};']
    code = [block(painter, 'class PainterHighQualityEnabler'),
        re.search(r'constexpr int kTypingDotsCount = \d+;', action)[0],
        block(action, 'class SendActionAnimation::Impl'),
        block(action, 'class TypingAnimation :'),
        block(action, 'const TypingAnimation::MetaData TypingAnimation::kMeta'),
        block(action, 'void TypingAnimation::paint(')]
    folder.mkdir(parents=True, exist_ok=True)
    (folder/'typing_original.inc').write_text('\n\n'.join(code)+'\n', encoding='utf-8')
    (folder/'typing_ease.inc').write_text(block(ease, 'transition easeOutCirc =')+'\n', encoding='utf-8')
    (folder/'typing_styles.inc').write_text('\n'.join(style_code)+'\n', encoding='utf-8')
    (folder/'provenance.json').write_text(json.dumps(dict(fingerprint=fingerprint, files=fingerprints), indent=2)+'\n', encoding='utf-8')
    return fingerprint


def header(data):
    rows = ['// Generated only from the independent pinned original renderer. Do not edit cases.',
        '// TDesktop GPL-3.0-or-later; lib_ui Apache-2.0. Source recipe in scripts/native_typing_renderer.',
        '#pragma once', '#include <array>', '',
        'namespace telegram_like::client::app_desktop::typing_reference {',
        'struct Case { int elapsed; bool disabled; double dpr; const char* ink; const char* sha256; };',
        f'inline constexpr auto kSourceFingerprint = "{data["fingerprint"]}";',
        f'inline constexpr auto kQtVersion = "{data["qt_compile"]}";',
        f'inline constexpr int kWidth = {data["width"]};',
        'inline constexpr std::array<std::array<const char*,3>,4> kDialogColors{{'+
            ','.join('{'+','.join(json.dumps(color) for color in row)+'}' for row in data['dialog_colors'])+'}};',
        'inline constexpr std::array<const char*,4> kHeaderColors{'+','.join(json.dumps(color) for color in data['header_colors'])+'};',
        f'inline constexpr std::array<Case, {len(data["cases"])}> kCases{{{{']
    for case in data['cases']:
        rows.append('    {'+f'{case["elapsed"]}, {str(case["disabled"]).lower()}, {case["dpr"]}, "{case["ink"]}", "{case["sha256"]}"'+'},')
    rows += ['}};', '} // namespace telegram_like::client::app_desktop::typing_reference', '']
    return '\n'.join(rows).encode()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', type=Path, required=True)
    parser.add_argument('--lib-ui-root', type=Path, required=True)
    parser.add_argument('--prepare-dir', type=Path)
    parser.add_argument('--renderer', type=Path)
    parser.add_argument('--qt-bin', type=Path, default=Path('C:/Qt/6.11.3/msvc2022_64/bin'))
    parser.add_argument('--expected-qt-version', default='6.11.3')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--write', action='store_true')
    mode.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    if args.prepare_dir:
        fingerprint = prepare(args.reference_root, args.lib_ui_root, args.prepare_dir)
        print('Prepared independent original typing fragments:', fingerprint)
        return
    if not args.renderer or not (args.write or args.verify_only):
        parser.error('use --prepare-dir or --renderer with --write/--verify-only')
    with tempfile.TemporaryDirectory(prefix='native-typing-original-') as temporary:
        folder = Path(temporary)
        fingerprint = prepare(args.reference_root, args.lib_ui_root, folder)
        result = folder/'frames.json'
        env = os.environ.copy()
        env['PATH'] = str(args.qt_bin)+os.pathsep+env.get('PATH', '')
        subprocess.run([str(args.renderer.resolve()), str(result)], env=env, check=True, timeout=60)
        data = json.loads(result.read_text(encoding='utf-8'))
        assert data['schema'] == 'native-typing-reference/v1'
        assert data['fingerprint'] == fingerprint, 'reference renderer predates original inputs/recipe'
        assert data['qt_compile'] == data['qt_runtime'] == args.expected_qt_version
        payload = header(data)
        if args.write:
            TARGET.write_bytes(payload)
        else:
            assert TARGET.read_bytes() == payload, 'independent original typing fixture differs'
        print('Wrote' if args.write else 'Verified', len(data['cases']), 'original typing DPR/time/color rasters; width', data['width'], 'Qt', data['qt_runtime'])


if __name__ == '__main__':
    main()
