"""Supply KDE's application palette as well as the Qt platform palette."""
import configparser
from pathlib import Path
import sys


def stage(root):
    scheme = configparser.ConfigParser()
    scheme.optionxform = str
    scheme['General'] = {'Name': 'dreamyOS Dark', 'ColorScheme': 'dreamyos-dark'}
    scheme['Icons'] = {'Theme': 'breeze-dark'}
    backgrounds = {
        'Window': ('53,53,53', '48,48,48'),
        'View': ('38,38,38', '48,48,48'),
        'Button': ('64,64,64', '73,73,73'),
        'Selection': ('53,132,228', '53,132,228'),
        'Tooltip': ('36,36,36', '48,48,48'),
        'Complementary': ('38,38,38', '48,48,48'),
        'Header': ('53,53,53', '48,48,48'),
    }
    for name, (normal, alternate) in backgrounds.items():
        scheme['Colors:' + name] = {
            'BackgroundNormal': normal, 'BackgroundAlternate': alternate,
            'ForegroundNormal': '255,255,255' if name == 'Selection' else '238,238,236',
            'ForegroundInactive': '160,160,160', 'ForegroundActive': '120,174,237',
            'ForegroundLink': '120,174,237', 'ForegroundVisited': '182,155,215',
            'ForegroundNegative': '246,97,81', 'ForegroundNeutral': '246,211,45',
            'ForegroundPositive': '87,227,137',
            'DecorationFocus': '53,132,228', 'DecorationHover': '120,174,237',
        }
    scheme['ColorEffects:Disabled'] = {
        'Enable': 'true', 'ChangeSelectionColor': 'true', 'Color': '53,53,53',
        'ColorEffect': '0', 'ContrastAmount': '0.5', 'ContrastEffect': '1',
        'IntensityAmount': '0', 'IntensityEffect': '0',
    }
    scheme['ColorEffects:Inactive'] = {'Enable': 'false', 'ChangeSelectionColor': 'false'}
    scheme['WM'] = {
        'activeBackground': '53,53,53', 'activeForeground': '238,238,236',
        'inactiveBackground': '48,48,48', 'inactiveForeground': '160,160,160',
    }
    directory = root/'usr/share/color-schemes'
    directory.mkdir(parents=True, exist_ok=True)
    with (directory/'dreamyos-dark.colors').open('w') as output:
        scheme.write(output)
    # KDE applications construct their own palette from kdeglobals at startup.
    # Keep defaults in XDG_CONFIG_DIRS so per-user selections remain writable.
    with (root/'etc/xdg/kdeglobals').open('w') as output:
        scheme.write(output)


if __name__ == '__main__':
    stage(Path(sys.argv[1]))
