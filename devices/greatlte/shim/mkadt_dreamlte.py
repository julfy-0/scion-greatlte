#!/usr/bin/env python3
"""Build the Galaxy Note8 / S8 (greatlte / dreamlte, Exynos 8895) ADT for scion-kernel (BCM2837)."""
import argparse
import os
import struct
from pathlib import Path

import adt
import mkadt

DRAM_BASE = 0x880000000
DRAM_SIZE = 0x70000000
FB_PHYS, FB_W, FB_H = 0xcc000000, 1440, 2960
TIMEBASE = 26000000
NVRAM_BANK_SIZE = 0x2000
PRAM_BASE = 0x8f1000000
PRAM_SIZE = 0x4000


def padded(s, size):
    return s.encode('ascii').ljust(size, b'\0')[:size]


def set_prop(node, name, value):
    for i, (key, flags, _) in enumerate(node.props):
        if key == name:
            node.props[i] = (key, flags, value)
            return
    node.props.append((name, 0, value))


def child(node, name):
    for candidate in node.children:
        if candidate.prop('name') == mkadt.cstr(name):
            return candidate
    return None


def build_nvram_image():
    image = bytearray(NVRAM_BANK_SIZE)

    def chrp_header(off, sig, size_bytes, name):
        blocks = size_bytes // 16
        image[off] = sig
        struct.pack_into('<H', image, off + 2, blocks)
        nb = name.encode('ascii')
        image[off + 4:off + 4 + len(nb)] = nb
        s = image[off] + sum(image[off + 2:off + 16])
        while s > 0xff:
            s = (s & 0xff) + (s >> 8)
        image[off + 1] = s

    chrp_header(0x00, 0x5a, 0x20, 'nvram')
    chrp_header(0x20, 0x70, NVRAM_BANK_SIZE - 0x20, 'common')
    struct.pack_into('<I', image, 20, 1)  # generation = 1
    lo, hi = 1, 0
    for b in image[20:NVRAM_BANK_SIZE]:
        lo = (lo + b) % 65521
        hi = (hi + lo) % 65521
    struct.pack_into('<I', image, 16, (hi << 16) | lo)
    return bytes(image)


def build(canvas=(FB_W, FB_H)):
    root = mkadt.build(seed=os.urandom(64), qemu=True)
    set_prop(root, 'compatible',
             mkadt.cstr('D22AP') +
             mkadt.cstr('iPhone10,3') +
             mkadt.cstr('samsung,greatlte') +
             mkadt.cstr('samsung,dreamlte') +
             mkadt.cstr('samsung,exynos8895') +
             mkadt.cstr('AppleARM'))
    set_prop(root, 'platform-name', mkadt.cstr('t8015'))
    set_prop(root, 'serial-number', padded('GR8NOTE80001', 32))
    set_prop(root, 'mlb-serial-number', padded('GR8NOTE80001MLB00', 32))
    set_prop(root, 'model-number', padded('SM-N950FD', 32))
    set_prop(root, 'region-info', padded('LL/A', 32))
    set_prop(root, 'regulatory-model-number', padded('greatlte', 32))

    chosen = child(root, 'chosen')
    if chosen is None:
        raise ValueError('missing donor ADT node chosen')
    set_prop(chosen, 'dram-base', mkadt.u64(DRAM_BASE))
    set_prop(chosen, 'dram-size', mkadt.u64(DRAM_SIZE))
    set_prop(chosen, 'hakios-extra-ram', mkadt.u64(
        0x8f2000000, 0x8e000000,
        0x92400000, 0x1ec00000,
        0xb1200000, 0x0b600000,
        0xc0100000, 0x03f00000,
    ))
    set_prop(chosen, 'board-id', mkadt.u32(0x06))
    set_prop(chosen, 'mac-address-wifi0', bytes([0x02, 0x52, 0x44, 0x57, 0x00, 0x01]))
    set_prop(chosen, 'mac-address-bluetooth0', bytes([0x02, 0x52, 0x44, 0x57, 0x00, 0x02]))
    set_prop(chosen, 'software-behavior', bytes(16))
    set_prop(chosen, 'debug-enabled', mkadt.u32(1))
    set_prop(chosen, 'display-scale', mkadt.u32(3))
    set_prop(chosen, 'display-rotation', mkadt.u32(0))
    set_prop(chosen, 'psci-method', mkadt.cstr('smc'))
    set_prop(chosen, 'embedded-panic-log-size', mkadt.u32(PRAM_SIZE))
    set_prop(chosen, 'nvram-bank-size', mkadt.u32(NVRAM_BANK_SIZE))
    set_prop(chosen, 'nvram-bank-count', mkadt.u32(1))
    set_prop(chosen, 'nvram-current-bank', mkadt.u32(0))
    set_prop(chosen, 'nvram-proxy-data', build_nvram_image())
    set_prop(chosen, 'firmware-version', mkadt.cstr('greatlte-entry'))
    set_prop(chosen, 'system-firmware-version', mkadt.cstr('greatlte-entry'))

    defaults = child(root, 'defaults')
    if defaults is None:
        raise ValueError('missing donor ADT node defaults')
    set_prop(defaults, 'kern.vm_compressor', mkadt.u32(2))

    product = child(root, 'product')
    if product is None:
        product = mkadt.node('product', [('AAPL,phandle', mkadt.u32(990))])
        root.children.append(product)
    set_prop(product, 'artwork-display-gamut', mkadt.cstr('sRGB'))
    camera = child(product, 'camera')
    if camera is None:
        camera = mkadt.node('camera', [('AAPL,phandle', mkadt.u32(991)), ('flash', mkadt.u32(1))])
        product.children.append(camera)
    else:
        set_prop(camera, 'flash', mkadt.u32(1))
    haptics = child(product, 'haptics')
    if haptics is None:
        haptics = mkadt.node('haptics', [
            ('AAPL,phandle', mkadt.u32(992)),
            ('closed-loop', mkadt.u32(1)),
            ('supports-3rd-party-haptics', mkadt.u32(1)),
        ])
        product.children.append(haptics)
    else:
        set_prop(haptics, 'closed-loop', mkadt.u32(1))
        set_prop(haptics, 'supports-3rd-party-haptics', mkadt.u32(1))

    cpus = child(root, 'cpus')
    if cpus is None:
        raise ValueError('missing donor ADT node cpus')
    # BCM2837 board_config has MAX_CPU_CLUSTERS == 1; omit cluster-id and use u64 frequencies (as xnuloader).
    # cpu0..cpu3: Cortex-A53 (MPIDR 0x100..0x103, boot on 0x100); cpu4..cpu7: Exynos M2 big cores (0x000..0x003).
    cpu_specs = [
        (i, 0x100 + i, 1690000000, True) for i in range(4)
    ] + [
        (4 + i, i, 2314000000, False) for i in range(4)
    ]
    cpus.children = []
    for cid, mpidr, freq, is_small in cpu_specs:
        props = [
            ('AAPL,phandle', mkadt.u32(900 + cid)),
            ('device_type', mkadt.cstr('cpu')),
            ('state', mkadt.cstr('running' if cid == 0 else 'off')),
            ('reg', mkadt.u32(mpidr)),
            ('cpu-id', mkadt.u32(cid)),
            ('timebase-frequency', mkadt.u64(TIMEBASE)),
            ('fixed-frequency', mkadt.u64(TIMEBASE)),
            ('clock-frequency', mkadt.u64(freq)),
            ('bus-frequency', mkadt.u64(100000000)),
            ('memory-frequency', mkadt.u64(100000000)),
            ('peripheral-frequency', mkadt.u64(TIMEBASE)),
        ]
        if is_small:
            props.append(('small-core', mkadt.u32(1)))
        cpus.children.append(mkadt.node(f'cpu{cid}', props))

    arm_io = child(root, 'arm-io')
    if arm_io is None:
        raise ValueError('missing donor ADT node arm-io')
    set_prop(arm_io, 'device_type', mkadt.cstr('greatlte'))
    set_prop(arm_io, 'compatible', mkadt.cstr('samsung,exynos8895-io') + mkadt.cstr('arm-io'))
    set_prop(arm_io, '#address-cells', mkadt.u32(2))
    set_prop(arm_io, '#size-cells', mkadt.u32(2))
    set_prop(arm_io, 'ranges', mkadt.u64(0, 0x10000000, 0x10000000))
    arm_io.children = [n for n in arm_io.children if n.prop('name') == mkadt.cstr('wdt')]
    arm_io.children.append(mkadt.node('gic', [
        ('device_type', mkadt.cstr('interrupt-controller')),
        ('compatible', mkadt.cstr('arm,gic-400')),
        ('reg', mkadt.u64(0x0201000, 0x1000, 0x0202000, 0x2000)),
    ]))
    arm_io.children.append(mkadt.node('wlan', [
        ('device_type', mkadt.cstr('wlan')),
        ('compatible', mkadt.cstr('marconi-wifi')),
    ]))
    arm_io.children.append(mkadt.node('disp0', [
        ('device_type', mkadt.cstr('display-subsystem')),
        ('compatible', mkadt.cstr('samsung,greatlte-display') + mkadt.cstr('samsung,dreamlte-display')),
        ('canvas-width', mkadt.u32(canvas[0])),
        ('canvas-height', mkadt.u32(canvas[1])),
    ]))
    arm_io.children.append(mkadt.node('isp', [
        ('camera-rear', mkadt.u32(1)),
    ]))

    root.children = [n for n in root.children if n.prop('name') not in
                     (mkadt.cstr('sweet-fbcon'), mkadt.cstr('sweet-ufs'), mkadt.cstr('options'), mkadt.cstr('pram'))]
    root.children.append(mkadt.node('options', []))
    root.children.append(mkadt.node('pram', [
        ('reg', mkadt.u64(PRAM_BASE, PRAM_SIZE)),
    ]))
    return root


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--canvas', default=f'{FB_W}x{FB_H}',
                        help='display size presented to iOS, WxH')
    args = parser.parse_args()
    blob = adt.serialize(build(tuple(int(v) for v in args.canvas.split('x'))))
    args.output.write_bytes(blob)
    print(f'{args.output}: {len(blob)} bytes')
