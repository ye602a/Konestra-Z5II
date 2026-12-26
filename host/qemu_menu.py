"""Optional synthetic key transport for an isolated build of PR 2.

Apply only to hashed upstream sources in the fresh, external GPL QEMU
build. This project distributes neither the resulting tree nor QEMU.
"""
from hashlib import sha256


def checked(file, digest):
    raw = file.read_bytes()
    if sha256(raw).hexdigest() != digest:
        raise ValueError("unexpected PR 2 source " + file.name)
    return raw.decode()


def once(src, marker, replacement):
    if src.count(marker) != 1:
        raise ValueError("QEMU source marker moved: " + marker[:32])
    return src.replace(marker, replacement)


def apply(src, *, shared_i2c=False):
    peer = src / "hw/arm/nikon-z63-mcu.h"
    board = src / "hw/arm/nikon-z63.c"
    m = checked(peer, "aecb7747995d06749c9c4222b0a1f368dfd680f7b1686ce69af7b50302484d5e")
    b = checked(board, "18bacb67bdfdda41bc7b207978cb315674a6117329b9d07106e3f1e6db985dc3")
    m = once(m, "Z63_MCU_STEP_NS     50000", "Z63_MCU_STEP_NS     5000000")
    m = once(m, "    unsigned out_pos;", """    unsigned out_pos;
    unsigned ui_retries;
    int64_t ui_next_edge;""")
    m = once(m, '{ "menu", 0x43 },', '{ "menu", 0x43 }, { "center", 0x2a }, { "i", 0x48 },')
    # Match z5ii_qemu_ui.py's normal key reports, including release.
    m = once(m, "    z63_mcu_send(m, 2, 1, key, sizeof(key));\n    z63_mcu_schedule(m);",
             """    key[15] = 6;
    z63_mcu_send(m, 2, 2, key, sizeof(key));
    error_report("FXPEER frames=%u busy=%d pos=%u queued=%u",
                 m->frames_out, (int)m->out_busy, m->out_pos, g_queue_get_length(m->queue));
    z63_mcu_schedule(m);""")
    # QOM completion is only enqueue. Time the switch from the serial
    # transfer of that report, independent of any guest observer.
    sent = '            z63_mcu_log("->", m->frames_out++, m->out);'
    m = once(m, sent, sent + """
            if (m->out[0] == 2 && m->out[1] == 2 && m->out[2] == 124 &&
                !m->out[3] && m->out[8] == 1 && m->out[23] == 6) {
                error_report("FXSW frame=%u ns=%" PRId64, m->frames_out,
                             qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
            }""")
    # Only the emulator's synthetic MCU drives this line. Leave the
    # controller and the guest interrupt mask entirely under guest control.
    dequeue = "    if (!m->out_busy && m->in_pos == 0 && !g_queue_is_empty(m->queue)) {"
    m = once(m, dequeue, r"""
    const uint32_t rx = 1u << Z63_MCU_LINE_RX;
    const bool armed = (m->ext->edge[0] & rx) && (m->ext->polarity[0] & rx) &&
                       !((m->ext->mask[0] | m->ext->pending[0]) & rx);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (m->out_busy && m->rx_ready && !m->out_pos && m->ui_retries < 8) {
        if (now >= m->ui_next_edge) {
            if (armed && !m->sio->pio[Z63_MCU_INST_RX].tx_queued) {
                /* A consumed edge with no serial clocks. Reassert the
                 * SAME frame, never dequeue or restart a partial one. */
                m->rx_ready = false;
                z63_mcu_lines(m);
                m->rx_ready = true;
                z63_mcu_lines(m);
                error_report("FXRX frames=%u retry=%u", m->frames_out, ++m->ui_retries);
            }
            m->ui_next_edge = now + 50000000;
        }
        timer_mod(m->step_timer, m->ui_next_edge);
    }
""" + dequeue + """
        if (!armed) {
            z63_mcu_schedule(m);
            return;
        }
        m->ui_retries = 0;
        m->ui_next_edge = now + 50000000;
        timer_mod(m->step_timer, m->ui_next_edge);""")
    # Diagnostic variants of the upstream, opt-in, single-shot property.
    # The APPLV flag at +0x7a is one byte, preserve its neighbours.
    marker = "    value = 1;\n    cpu_physical_memory_write(0x0A0338C94CULL, &value, 4);"
    b = once(b, marker, """    const char *setting = getenv("Z5II_UI_READY_BITS");
    unsigned bits = setting ? (unsigned)g_ascii_strtoull(setting, NULL, 10) & 31u : 19u;
    error_report("FXREADY bits=%u", bits);
""" + marker)
    for i, addr in enumerate(("338C948", "338C94C", "345D2B0", "3D20560", "34363E2")):
        call = f"cpu_physical_memory_write(0x0A0{addr}ULL, &value, 4);"
        b = once(b, "    " + call, "    if (bits & %du) {\n        %s\n    }" %
                 (1 << i, call if i < 4 else call.replace(", 4);", ", 1);")))
    # The synthetic peer returned before the existing board-level inputs
    # were composed. In particular port 3 bit 1 falsely asserted Slot 2 CD.
    reader = """        return z63_mcu_gpio(&s->mcu, addr / 4,
                            s->gpio_config[0][addr / 4]);"""
    b = once(b, reader, """        uint16_t pins = z63_mcu_gpio(&s->mcu, addr / 4,
                                      s->gpio_config[0][addr / 4]);
        return z63_gpio_board_inputs(s, addr, pins);""")
    if not shared_i2c:
        b = separate_temperature(b)
    gfx = src / "hw/arm/nikon-z63-gfx.h"
    g = checked(gfx, "6f9f9194ea11d1143fb8272d3126adfe6e5b1b0cf629105bbf94e844617d4235")
    direction = "    if (vstep >= 0 || hstep <= 0) {"
    # Unmodified VR input selects a 90 degree layer commit on this body.
    # A unit step on the transposed axes needs no interpolation. Reject
    # unknown signs, origins, crop modes and sizes as before.
    g = once(g, direction, """    bool portrait = sw == 960 && sh == 1280 && tw == sh && th == sw &&
                    vstep == 2048 && hstep == -2048 && p[7] == (sh-1)*2048 &&
                    !p[0] && !p[2] && !p[5] && !p[6] && !p[8] && p[10] == 10;
    if (portrait && g->op2_jobs <= 2) {
        error_report("FXROT src=%ux%u dst=%ux%u v=%d h=%d start=%u", sw, sh,
                     tw, th, vstep, hstep, p[7]);
    }
    if (!portrait && (vstep >= 0 || hstep <= 0)) {""")
    sample = "                int sx0 = (int)(fx >> 11), sy0 = (int)(fy >> 11);"
    g = once(g, sample, """                if (portrait) {
                    fx = (int64_t)y * vstep;
                    fy = (int64_t)p[7] + (int64_t)(x + k) * hstep;
                }
""" + sample)
    gfx.write_text(g)
    peer.write_text(m)
    board.write_text(b)


def separate_temperature(b):
    """Bank 3, 0x48 is read as signed 12-bit samples by the C 1.20 RTOS.

    Only model its two observed registers. The temperature is a synthetic
    input. The firmware controls its sampling, averaging and power policy.
    No claim about a specific physical chip, calibration, or threshold.
    """
    state = "    bool i2c_to_touch[Z63_I2C_BANKS];"
    b = once(b, state, """    bool ui_temp_selected, ui_temp_addressed;
    uint8_t ui_temp_pointer, ui_temp_offset, ui_temp_config[2];
    unsigned ui_temp_reads;
""" + state)
    start = b.index("    s->i2c_to_touch[bank] = (bank ==")
    end = b.index("    if (s->i2c_to_touch[bank])", start)
    b = once(b, b[start:end], """    if (bank == 3) {
        s->ui_temp_selected = address == 0x48;
        if (s->ui_temp_selected) {
            s->i2c_to_touch[bank] = false;
            s->ui_temp_addressed = receive;
            s->ui_temp_offset = 0;
            return true;
        }
    }
    s->i2c_to_touch[bank] = (bank == Z63_TOUCH_BANK &&
                             address == Z63_TOUCH_ADDRESS) ||
                            (bank == 3 && address == 0x38);
""")
    write = "    return s->i2c_to_touch[bank] ? z63_touch_write(&s->touch, byte)"
    b = once(b, write, """    if (bank == 3 && s->ui_temp_selected) {
        if (!s->ui_temp_addressed) {
            s->ui_temp_addressed = true;
            s->ui_temp_pointer = byte;
            return byte <= 1;
        }
        if (s->ui_temp_pointer != 1 || s->ui_temp_offset >= 2) {
            return false;
        }
        s->ui_temp_config[s->ui_temp_offset++] = byte;
        return true;
    }
""" + write)
    read = "    return s->i2c_to_touch[bank] ? z63_touch_read(&s->touch, byte)"
    b = once(b, read, """    if (bank == 3 && s->ui_temp_selected) {
        unsigned pos = s->ui_temp_offset;
        if (pos >= 2 || s->ui_temp_pointer > 1) {
            return false;
        }
        if (s->ui_temp_pointer == 0) {
            const char *fixture = getenv("Z5II_UI_TEMPERATURE");
            unsigned sample = fixture && !strcmp(fixture, "hot") ? 1085 : 400;
            *byte = pos ? (sample << 4) & 0xff : sample >> 4;
            if (pos && ++s->ui_temp_reads <= 8) {
                error_report("FXTEMP bank=%u device=72 sample=%u read=%u",
                             bank, sample, s->ui_temp_reads);
            }
        } else {
            *byte = s->ui_temp_config[pos];
        }
        s->ui_temp_offset++;
        return true;
    }
""" + read)
    stop = "    if (s->i2c_to_touch[bank]) {\n        s->touch.selected = false;"
    return once(b, stop, """    if (bank == 3 && s->ui_temp_selected) {
        s->ui_temp_selected = false;
        return;
    }
""" + stop)
