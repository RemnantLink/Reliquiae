#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Check WCAG relative luminance ratios for the resolved Reliquiae QSS colors."""

from pathlib import Path
import re

QT = Path(__file__).resolve().parents[2] / 'src/qt'


def luminance(rgb):
    def linear(channel):
        c = int(channel, 16) / 255
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4

    return sum(k * linear(rgb[i:i+2]) for k, i in zip((0.2126, 0.7152, 0.0722), (1, 3, 5)))


def main():
    source = (QT / 'reliquiaestyle.cpp').read_text()
    fields = re.search(r'struct Colors\s*\{\s*QString ([^;]+);', source).group(1)
    names = [name.strip() for name in fields.split(',')]
    tokens = dict(re.findall(r'replace\("@(\w+)", c\.(\w+)\)', source))
    used = set(re.findall(r'@(\w+)', (QT / 'res/reliquiae.qss').read_text()))
    if used - tokens.keys():
        raise ValueError(f'Unresolved tokens {used - tokens.keys()}')
    # Include delegate-painted text, hover, selection and notice backgrounds.
    # line and edge separate decorative regions. field identifies controls.
    base = 'canvas surface subtle tint'
    checks = [
        ('ink', base + ' mint sand', 4.5),
        ('muted', base, 4.5),
        ('accent', base, 4.5),
        ('onPrimary', 'primary', 4.5),
        ('success', base + ' mint', 4.5),
        ('attention', base + ' sand', 4.5),
        ('field', 'surface subtle canvas', 3),
        ('primary', 'surface tint', 3),
        ('focus', base, 3),
        ('transaction_confirmed', 'primary', 3),
        ('down', 'surface subtle', 3),
    ]
    passed = True
    for theme in ('LIGHT', 'DARK'):
        values = re.search(r'const Colors ' + theme + r'\{([^}]+)\}', source).group(1)
        values = re.findall(r'"([^"]+)"', values)
        if len(values) != len(names):
            raise ValueError(f'Unexpected {theme} palette size')
        palette = dict(zip(names, values))
        light = {key: luminance(palette[name]) for key, name in tokens.items() if key != 'veil'}
        # Solid foreground pixels of the two PNGs referenced by the QSS.
        light.update(transaction_confirmed=luminance('#000000'), down=luminance('#838aaa'))
        for text, backgrounds, threshold in checks:
            for background in backgrounds.split():
                low, high = sorted((light[text], light[background]))
                ratio = (high + 0.05) / (low + 0.05)
                result = 'PASS' if ratio >= threshold else 'FAIL'
                print(f'{theme} {text}/{background} {ratio:.2f}:1 (minimum {threshold}:1) {result}')
                passed &= ratio >= threshold
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
