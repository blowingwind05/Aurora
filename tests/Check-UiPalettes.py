#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Keep UI color decisions in named palettes. Run from any directory."""
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
ANDROID = ROOT / 'mobile/android/app/src/main'
IOS = ROOT / 'mobile/ios'
KIT = IOS / 'Sources/AuroraMobileKit'
QML = ROOT / 'desktop/app/qml'
SESSION = ROOT / 'desktop/runtime/stream/qt-session'
errors = []


def require(ok, message):
    if not ok:
        errors.append(message)


def read(path):
    return path.read_text(encoding='utf-8')


def audit(folder, glob, palette, pattern):
    for p in folder.rglob(glob):
        if p == palette:
            continue
        for n, line in enumerate(read(p).splitlines(), 1):
            if not line.lstrip().startswith(('//', '*')) and re.search(pattern, line):
                errors.append(f'{p.relative_to(ROOT)}:{n}: use a named palette entry: {line.strip()}')


kt = ANDROID / 'kotlin/io/github/blowingwind05/aurora/ui'
android_palette = kt / 'theme/AuroraPalette.kt'
ios_palette = KIT / 'UI/AuroraPalette.swift'
theme = QML / 'common/AuroraTheme.qml'
audit(ANDROID / 'kotlin', '*.kt', android_palette,
      r'\bColor\s*[.(]|\bColorUtils\.|\bcopy\s*\(\s*alpha\s*=|\.alpha\([^)]*?(?<!\d)\.\d+f')
audit(KIT, '*.swift', ios_palette,
      r'\b(?:NS|UI|CG)?Color\s*[.(]|(?<!\w)\.(?:white|black|clear(?!\s*\()|cyan|green|red|gray|orange|purple|blue|yellow|pink|indigo|mint|teal|brown)\b'
      r'|\.withAlphaComponent\(|\.opacity\([^)]*?\.\d+')
audit(QML, '*.qml', theme,
      r'["\x27](?:#[\da-fA-F]{3,8}|transparent|white|black|red|green|blue|gray)["\x27]'
      r'|Qt\.(?:rgba?|hsla|hsva|lighter|darker|tint|alpha)\s*\(|\bopacity:\s*[^/]*?(?<!\d)\.\d+')
for root in (ROOT / 'desktop/app/src', SESSION):
    for p in root.rglob('*'):
        if p.suffix not in {'.cpp', '.mm', '.h'} or p.name.endswith(('Tests.cpp','Test.cpp','Palette.h')):
            continue
        for n, line in enumerate(read(p).splitlines(), 1):
            if re.search(r'\bQColor\s*[(\{]\s*(?:0x|\d|"#)|\bQColor::from(?:Rgb|Hsv)|\bcolorWithRed:', line):
                errors.append(f'{p.relative_to(ROOT)}:{n}: use the native palette')

for file, rules in [
        (android_palette, ['Blue = Color(0xFF087CF5)', 'PrimarySolid = Color(0xFF076BD3)',
                           'LoginFill = Blue', 'LoginDisabled = LoginFill.copy']),
        (ios_palette, ['loginFill = blue', 'loginDisabled = loginFill.opacity',
                       'blue = Color(red: 0x08 /', 'primarySolid = Color(red: 0x07 /']),
        (kt / 'screens/AuroraPages.kt', ['login = true', 'login = login']),
        (next(kt.rglob('AuroraSheetHost.kt')), ['onConfirmAddAccount, login = true']),
        (kt / 'components/AuroraWidgets.kt', ['if (login) AuroraColors.LoginFill else AuroraColors.PrimarySolid',
                                              'if (login) AuroraColors.LoginDisabled else AuroraColors.PrimaryDisabled']),
        (KIT / 'UI/AuroraAccountViews.swift', ['login: true, action: store.signIn']),
        (KIT / 'UI/AuroraHomeSheet.swift', ['login: true, action: addAccount']),
        (KIT / 'UI/AuroraMobileViews.swift', ['AuroraPalette.loginDisabled : AuroraPalette.loginFill',
                                              'AuroraPalette.primaryDisabled : AuroraPalette.primarySolid']),
        (QML / 'stream/ConnectionStage.qml', ['import "../common" as Aurora', 'Aurora.AuroraTheme.surface']),
        (SESSION / 'connection-stage.qrc', ['prefix="/aurora/common"', '<file>AuroraTheme.qml</file>',
                                            'alias="qmldir">connection-theme.qmldir']),
        (SESSION / 'connection-theme.qmldir', ['singleton AuroraTheme 1.0 AuroraTheme.qml']),
        (ROOT / 'desktop/packaging/Build-Mac-Streamer.sh', ['app/qml/common/AuroraTheme.qml']),
        (ROOT / 'desktop/packaging/Build-Windows-Streamer.ps1', ['app/qml/common/AuroraTheme.qml']),
        (IOS / 'project.yml', ['AuroraIcons.xcassets', 'ASSETCATALOG_COMPILER_APPICON_NAME: AppIcon']),
        (IOS / 'Build-iOS.sh', ['Prepare-AppIcon.swift', 'Resources/aurora_logo.png'])]:
    for value in rules:
        require(value in read(file), f'{file.relative_to(ROOT)}: missing {value}')

# The native-touch glyph is distributed by both apps, including offline builds.
bootstrap = read(ROOT / 'docs/visual-design/assets/icons/bootstrap/LICENSE').strip()
require(bootstrap in read(ANDROID / 'assets/licenses/icons.txt'), 'Android: missing Bootstrap Icons license')
require(any(bootstrap in read(p) for p in (KIT / 'Resources').glob('*.txt')),
        'iOS: missing bundled Bootstrap Icons license')

# The persisted preset IDs also name the files in the three client bundles.
wallpapers = ROOT / 'desktop/Assets/Wallpapers'
credits = read(ANDROID / 'assets/licenses/wallpapers.txt').strip()
require(credits and credits == read(KIT / 'Resources/Wallpapers.txt').strip()
        and credits in read(ROOT / 'THIRD-PARTY-NOTICES.txt'), 'Wallpaper credits differ between platforms')
screensavers = {"aurora-gradient", "aurora-black", "aurora-gradient-icon", "aurora-black-icon", "aurora-gradient-caps", "aurora-black-caps", "aurora-paper", "aurora-blue"}
wire = read(ROOT / 'shared/protocol/aurora_session_wire.c')
wire_ids = re.findall(r'"(aurora-[a-z-]+)"', wire.split('privacy_presets[', 1)[1].split('};', 1)[0])
require(len(wire_ids) == 8 and set(wire_ids) == screensavers and wire_ids[0] == 'aurora-gradient',
        'Invalid shared screensaver catalog')
for folder in (wallpapers, ANDROID / 'assets/wallpapers', KIT / 'Resources',
               ROOT / 'docs/visual-design/assets/wallpapers/screensavers'):
    require({p.stem for p in folder.glob('aurora-*.webp')} == screensavers,
            f'{folder.relative_to(ROOT)}: unexpected screensaver set')
for number, name in enumerate(wire_ids, 1):
    curtain = (ROOT / f'desktop/runtime/host/assets/{number}.png').read_bytes()
    require(len(curtain) <= 8388608 and curtain[:8] == b'\x89PNG\r\n\x1a\n' and
            curtain[16:26] == bytes.fromhex('00000f00000008700802'), f'{name}: invalid 4K host PNG')
for photo in wallpapers.glob('*.webp'):
    if photo.stem.startswith('aurora-'):
        source = ROOT / 'docs/visual-design/assets/wallpapers/screensavers' / photo.name
        data = photo.read_bytes()
        require(data == source.read_bytes(), f'{photo.name}: preview differs from desktop')
        # The generator writes lossless VP8L. The two dimensions occupy 14 bits each.
        dimensions = int.from_bytes(data[21:25], 'little')
        require(data[12:16] == b'VP8L' and ((dimensions & 0x3fff) + 1, ((dimensions >> 14) & 0x3fff) + 1) == (3840, 2160),
                f'{photo.name}: expected a 3840x2160 lossless screensaver')
    else:
        require(photo.name in credits, f'Missing wallpaper credit for {photo.name}')
    for folder in (ANDROID / 'assets/wallpapers', KIT / 'Resources'):
        require((folder / photo.name).read_bytes() == photo.read_bytes(),
                f'{folder.relative_to(ROOT)}: {photo.name} differs from desktop')

master = (ROOT / 'desktop/Assets/Aurora.png').read_bytes()
res = ANDROID / 'res'
for p in [KIT / 'Resources/aurora_logo.png', res / 'drawable-nodpi/aurora_logo.png']:
    require(p.read_bytes() == master, f'{p.relative_to(ROOT)}: must match desktop brand master')
attr = '{http://schemas.android.com/apk/res/android}'
fg = ET.parse(res / 'drawable/ic_launcher_foreground.xml').getroot()
require(fg.get(attr+'drawable') == '@drawable/aurora_logo', 'Missing adaptive brand layer')
for name in ('ic_launcher', 'ic_launcher_round'):
    paths = set(res.glob(f'mipmap*/{name}.*'))
    require(paths == {res / d / (name+'.xml') for d in ['mipmap-anydpi','mipmap-anydpi-v26']},
            f'Unexpected {name} variants, check legacy fallbacks')
    adaptive = ET.parse(res / 'mipmap-anydpi-v26' / (name+'.xml'))
    for layer in ('foreground', 'monochrome'):
        require(adaptive.find(layer).get(attr+'drawable') == '@drawable/ic_launcher_foreground',
                f'{name}: invalid {layer}')
    fallback = ET.parse(res / 'mipmap-anydpi' / (name+'.xml'))
    require(fallback.find('.//bitmap').get(attr+'src') == '@drawable/aurora_logo', f'{name}: stale fallback')

if errors:
    sys.exit('\n'.join(errors))
print('UI palettes, login colors, standalone connection resources and launcher references passed')
