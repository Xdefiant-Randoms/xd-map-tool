import re

_KEY = re.compile(r'^(\s*)"([A-Za-z0-9_]+)":\s*(.*?),?\s*$')


def _scalar(text):
    text = text.strip()
    if text in ('null', ''):
        return None
    if text == 'true':
        return True
    if text == 'false':
        return False
    if text.startswith('"'):
        return text[1:-1]
    try:
        return float(text) if ('.' in text or 'e' in text.lower()) else int(text)
    except ValueError:
        return text


def iter_records(path, vec_keys=('BoundsMax', 'BoundsMin', 'ModelScale', 'Position', 'RotationDegrees',
                                 'RotationQuaternion', 'SourceAngles')):
    rec = None
    sub = None
    with open(path, encoding='utf-8', errors='replace') as stream:
        for line in stream:
            stripped = line.strip()
            if rec is None:
                if stripped == '{':
                    rec = {}
                continue
            indent = len(line) - len(line.lstrip())
            if sub is not None:
                if stripped.startswith('}'):
                    key, vals = sub
                    if key == 'RotationQuaternion':
                        rec[key] = (vals['W'], vals['X'], vals['Y'], vals['Z'])
                    else:
                        rec[key] = (vals['X'], vals['Y'], vals['Z'])
                    sub = None
                    continue
                m = _KEY.match(line)
                if m:
                    sub[1][m.group(2)] = _scalar(m.group(3))
                continue
            if indent <= 2 and stripped.rstrip(',') == '}':
                yield rec
                rec = None
                continue
            if indent != 4:
                continue
            m = _KEY.match(line)
            if not m:
                continue
            key, value = m.group(2), m.group(3)
            if value == '{' and key in vec_keys:
                sub = (key, {})
            elif value in ('{', '['):
                rec[key] = None
            else:
                rec[key] = _scalar(value)
