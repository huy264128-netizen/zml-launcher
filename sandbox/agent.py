"""Build the pinned upstream Java 8 agent without executing Gradle wrappers."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

deps = {
    "org/ow2/asm/asm/9.10.1/asm-9.10.1.jar": "ed825d10ab1399c8c0cb669e688cf0c8c82629b4c8399b58352b68e92ca10fcb",
    "org/ow2/asm/asm-tree/9.10.1/asm-tree-9.10.1.jar": "3dfb0d5b6a106cd40b5b250e39935fbf2f927f4477546a5369a3ac609cf0506b",
    "com/google/code/gson/gson/2.14.0/gson-2.14.0.jar": "2cbd119bf1961c28788310963dc80ba65f58cdeec1dd139c8bdb1240faa2c36f",
    "org/lwjgl/lwjgl/3.4.3/lwjgl-3.4.3.jar": "46eeca5471833c3cf5da3c1da015b41e3bb3eb16dd3da03f366886da10096751",
    "org/lwjgl/lwjgl-nfd/3.4.3/lwjgl-nfd-3.4.3.jar": "37df42d40a814eaa97cb60f44a82d5a7c20e183620fe939954040c37670acbbe",
    "org/lwjgl/lwjgl-sdl/3.4.3/lwjgl-sdl-3.4.3.jar": "dcb33abcbd946553176bb668be80d7adc60cb9d919ab5c71fb01fc51cacc4c8f",
}
out = Path(sys.argv[1]).resolve()
cache = out.parent / 'agent'
cache.mkdir(parents=True, exist_ok=True)
classpath = []
for path, digest in deps.items():
    jar = cache / Path(path).name
    if not jar.exists():
        with urllib.request.urlopen('https://repo.maven.apache.org/maven2/' + path, timeout=60) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(path)
        jar.write_bytes(data)
    if hashlib.sha256(jar.read_bytes()).hexdigest() != digest:
        raise ValueError(path)
    classpath.append(jar)


def relocate(value):
    for prefix in (b'org/objectweb/asm', b'com/google'):
        value = value.replace(prefix, b'com/modrinth/sandboxagent/' + prefix)
        dotted = prefix.replace(b'/', b'.')
        value = value.replace(dotted, b'com.modrinth.sandboxagent.' + dotted)
    return value


def shade(data):
    # Only constant-pool UTF8 entries contain names. Long and double use two slots.
    widths = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2, 9: 4, 10: 4, 11: 4,
              12: 4, 15: 3, 16: 2, 17: 4, 18: 4, 19: 2, 20: 2}
    result = bytearray(data[:10])
    count = int.from_bytes(data[8:10], 'big') - 1
    pos = 10
    while count:
        tag = data[pos]
        result.append(tag)
        pos += 1
        if tag == 1:
            size = int.from_bytes(data[pos:pos+2], 'big')
            pos += 2
            text = relocate(data[pos:pos+size])
            result.extend(len(text).to_bytes(2, 'big') + text)
        else:
            size = widths[tag]
            result.extend(data[pos:pos+size])
        pos += size
        count -= 2 if tag in (5, 6) else 1
    return result + data[pos:]


src = Path(__file__).parent / 'modrinth-sandbox/agent/src/main/java'
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run([sys.argv[2], '--release', '8', '-proc:none', '-encoding', 'UTF-8',
                    '-classpath', os.pathsep.join(map(str, classpath)), '-d', tmp,
                    *sorted(src.rglob('*.java'))], check=True)
    entries = {p.relative_to(tmp).as_posix(): p.read_bytes() for p in Path(tmp).rglob('*.class')}
    resources = src.parent / "resources"
    entries.update({p.relative_to(resources).as_posix(): p.read_bytes() for p in resources.rglob("*") if p.is_file()})
    for jar in classpath:
        if jar.name.startswith('lwjgl'):
            continue
        with zipfile.ZipFile(jar) as archive:
            for name in archive.namelist():
                if name.startswith(('org/objectweb/asm/', 'com/google/')) and name.endswith('.class'):
                    entries[name] = archive.read(name)
                elif 'LICENSE' in name or 'NOTICE' in name:
                    entries['META-INF/' + jar.name + '-' + Path(name).name] = archive.read(name)
    with zipfile.ZipFile(out.with_suffix('.tmp'), 'w') as archive:
        archive.writestr(zipfile.ZipInfo('META-INF/MANIFEST.MF'),
                         'Manifest-Version: 1.0\r\nPremain-Class: com.modrinth.sandboxagent.SandboxAgent\r\n'
                         'Can-Retransform-Classes: true\r\n\r\n')
        for name, data in sorted(entries.items()):
            archive.writestr(zipfile.ZipInfo(relocate(name.encode()).decode()),
                             shade(data) if name.endswith('.class') else data, zipfile.ZIP_DEFLATED)
    out.with_suffix('.tmp').replace(out)
