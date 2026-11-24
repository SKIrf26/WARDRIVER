#!/usr/bin/env python3
# Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
# SPDX-License-Identifier: GPL-3.0-or-later
"""SKIrf Wardriver Beta 2 user guide (ReportLab). Layout follows the other SKIrf guides."""
import os, sys
from reportlab.lib.pagesizes import letter
from reportlab.lib.units import inch
from reportlab.lib import colors
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.enums import TA_CENTER, TA_LEFT
from reportlab.platypus import (BaseDocTemplate, PageTemplate, Frame, Paragraph, Spacer, Table, TableStyle,
                                Image, PageBreak, KeepTogether, NextPageTemplate, Flowable, CondPageBreak)
from reportlab.platypus.tableofcontents import TableOfContents

OUT = sys.argv[1]
HERE = os.path.dirname(os.path.abspath(__file__))
SH = os.environ.get('GUIDE_SHOTS', os.path.join(HERE, 'shots'))
ACC = colors.HexColor('#F08000')      # SKIrf orange
INK = colors.HexColor('#1A1A1A')
MUTE = colors.HexColor('#666666')
LINE = colors.HexColor('#DDDDDD')
DARK = colors.HexColor('#1E2026')
TIPC = colors.HexColor('#27A86A')
REDC = colors.HexColor('#D23C3C')
TITLE = 'SKIrf Wardriver'
SUB = 'C5 CYD User Guide  -  Beta 2'

W, H = letter
LM = RM = 0.85 * inch
TM, BM = 0.95 * inch, 0.8 * inch

ss = {}
ss['body'] = ParagraphStyle('body', fontName='Helvetica', fontSize=9.6, leading=13.6, textColor=INK, spaceAfter=6)
ss['small'] = ParagraphStyle('small', parent=ss['body'], fontSize=8.4, leading=11.4, textColor=MUTE)
ss['cell'] = ParagraphStyle('cell', parent=ss['body'], fontSize=8.6, leading=11.2, spaceAfter=0)
ss['cellb'] = ParagraphStyle('cellb', parent=ss['cell'], fontName='Helvetica-Bold')
ss['cellh'] = ParagraphStyle('cellh', parent=ss['cell'], fontName='Helvetica-Bold', textColor=colors.white)
ss['h1'] = ParagraphStyle('h1', fontName='Helvetica-Bold', fontSize=19, leading=24, textColor=INK, spaceBefore=4, spaceAfter=10)
ss['h2'] = ParagraphStyle('h2', fontName='Helvetica-Bold', fontSize=12.5, leading=16, textColor=ACC, spaceBefore=10, spaceAfter=5)
ss['h3'] = ParagraphStyle('h3', fontName='Helvetica-Bold', fontSize=10.2, leading=13, textColor=INK, spaceBefore=6, spaceAfter=3)
ss['bul'] = ParagraphStyle('bul', parent=ss['body'], leftIndent=14, bulletIndent=2, spaceAfter=4)
ss['num'] = ParagraphStyle('num', parent=ss['body'], leftIndent=16, bulletIndent=0, spaceAfter=4)
ss['cap'] = ParagraphStyle('cap', parent=ss['small'], alignment=TA_CENTER, fontSize=7.8, leading=10)
ss['code'] = ParagraphStyle('code', fontName='Courier-Bold', fontSize=8.6, leading=11.5, textColor=INK, leftIndent=8)
ss['toc'] = ParagraphStyle('toc', fontName='Helvetica-Bold', fontSize=10, leading=14, textColor=INK)


def P(t, s='body'): return Paragraph(t, ss[s])
def B(items, s='bul'): return [Paragraph(t, ss[s], bulletText='•') for t in items]
def N(items): return [Paragraph(t, ss['num'], bulletText='%d.' % (i + 1)) for i, t in enumerate(items)]


class H1(Paragraph):
    def __init__(self, text):
        super().__init__(text, ss['h1']); self.toc_text = text


def h1(t): return H1(t)


def callout(kind, title, text):
    col = {'important': REDC, 'note': ACC, 'tip': TIPC}[kind]
    lab = {'important': 'IMPORTANT', 'note': 'NOTE', 'tip': 'TIP'}[kind]
    head = Paragraph('<font color="%s"><b>%s</b> %s</font>' % (col.hexval().replace('0x', '#'), lab, title), ss['cell'])
    body = Paragraph(text, ss['cell'])
    t = Table([[head], [body]], colWidths=[W - LM - RM - 20])
    t.setStyle(TableStyle([('BACKGROUND', (0, 0), (-1, -1), colors.HexColor('#F6F6F6')),
                           ('LINEBEFORE', (0, 0), (0, -1), 3, col),
                           ('LEFTPADDING', (0, 0), (-1, -1), 10), ('RIGHTPADDING', (0, 0), (-1, -1), 10),
                           ('TOPPADDING', (0, 0), (-1, 0), 7), ('BOTTOMPADDING', (0, -1), (-1, -1), 8),
                           ('TOPPADDING', (0, 1), (-1, 1), 2)]))
    return KeepTogether([Spacer(1, 4), t, Spacer(1, 8)])


def table(rows, widths, head=True, zebra=True):
    data = []
    for i, r in enumerate(rows):
        st = 'cellh' if (head and i == 0) else 'cell'
        data.append([Paragraph(c, ss['cellb'] if (j == 0 and not (head and i == 0)) else ss[st]) for j, c in enumerate(r)])
    tw = W - LM - RM
    t = Table(data, colWidths=[w * tw for w in widths], repeatRows=1 if head else 0)
    sty = [('VALIGN', (0, 0), (-1, -1), 'TOP'), ('LEFTPADDING', (0, 0), (-1, -1), 6), ('RIGHTPADDING', (0, 0), (-1, -1), 6),
           ('TOPPADDING', (0, 0), (-1, -1), 4), ('BOTTOMPADDING', (0, 0), (-1, -1), 4),
           ('LINEBELOW', (0, 0), (-1, -1), 0.4, LINE)]
    if head: sty += [('BACKGROUND', (0, 0), (-1, 0), DARK)]
    if zebra:
        for i in range(1 if head else 0, len(rows)):
            if i % 2 == 0: sty.append(('BACKGROUND', (0, i), (-1, i), colors.HexColor('#FAFAFA')))
    t.setStyle(TableStyle(sty))
    return KeepTogether([t, Spacer(1, 8)]) if len(rows) < 9 else t


def shots(items, width=1.62 * inch):
    cells, caps = [], []
    for f, c in items:
        p = os.path.join(SH, f + '.png')
        from PIL import Image as PI
        im = PI.open(p); ar = im.height / im.width
        cells.append(Image(p, width=width, height=width * ar)); caps.append(Paragraph(c, ss['cap']))
    t = Table([cells, caps], colWidths=[width + 0.22 * inch] * len(items))
    t.setStyle(TableStyle([('ALIGN', (0, 0), (-1, -1), 'CENTER'), ('VALIGN', (0, 0), (-1, -1), 'TOP'),
                           ('TOPPADDING', (0, 1), (-1, 1), 3)]))
    return KeepTogether([Spacer(1, 4), t, Spacer(1, 10)])


def side(img, caption, flow, width=1.75 * inch):
    from PIL import Image as PI
    p = os.path.join(SH, img + '.png'); im = PI.open(p); ar = im.height / im.width
    left = [Image(p, width=width, height=width * ar), Paragraph(caption, ss['cap'])]
    flat = []
    for f in flow:
        if isinstance(f, KeepTogether): flat += f._content
        else: flat.append(f)
    tw = W - LM - RM
    avail = tw - width - 0.25 * inch - 12
    for f in flat:
        if isinstance(f, Table) and sum(f._colWidths) > avail:
            k = avail / sum(f._colWidths); f._colWidths = [c * k for c in f._colWidths]; f._argW = list(f._colWidths)
    flow = flat
    t = Table([[left, flow]], colWidths=[width + 0.25 * inch, tw - width - 0.25 * inch])
    t.setStyle(TableStyle([('VALIGN', (0, 0), (-1, -1), 'TOP'), ('LEFTPADDING', (0, 0), (-1, -1), 0),
                           ('LEFTPADDING', (1, 0), (1, 0), 10)]))
    return t


# ---------------------------------------------------------------- page furniture
def on_page(c, doc):
    c.saveState()
    c.setFont('Helvetica-Bold', 7.6); c.setFillColor(ACC)
    c.drawString(LM, H - 0.55 * inch, 'SKIrf WARDRIVER')
    c.setFont('Helvetica', 7.6); c.setFillColor(MUTE)
    c.drawString(LM + 78, H - 0.55 * inch, SUB.replace('  -  ', '  ·  '))
    c.setStrokeColor(LINE); c.setLineWidth(0.6)
    c.line(LM, H - 0.64 * inch, W - RM, H - 0.64 * inch)
    c.line(LM, 0.62 * inch, W - RM, 0.62 * inch)
    c.setFont('Helvetica', 7.6)
    c.drawRightString(W - RM, 0.45 * inch, 'Page %d' % doc.page)
    c.restoreState()


def on_cover(c, doc):
    c.saveState()
    c.setFillColor(DARK); c.rect(0, H - 3.35 * inch, W, 3.35 * inch, stroke=0, fill=1)
    c.setFillColor(ACC); c.rect(0, H - 3.41 * inch, W, 0.06 * inch, stroke=0, fill=1)
    banner = os.path.join(HERE, '..', '..', 'docs', 'images', 'banner.png')
    from PIL import Image as PI
    im = PI.open(banner); bh = 3.2 * inch; bw = bh * im.width / im.height
    c.drawImage(banner, (W - bw) / 2, H - 3.35 * inch + (3.35 * inch - bh) / 2, width=bw, height=bh, mask='auto')
    c.setFillColor(INK); c.setFont('Helvetica-Bold', 21)
    c.drawCentredString(W / 2, H - 4.35 * inch, 'C5 CYD Edition')
    c.drawCentredString(W / 2, H - 4.72 * inch, 'User Guide and Start-up Guide')
    c.setFont('Helvetica', 13); c.setFillColor(colors.HexColor('#555555'))
    c.drawCentredString(W / 2, H - 5.02 * inch, 'NM-CYD-C5 (ESP32-C5)')
    c.drawCentredString(W / 2, H - 5.25 * inch, 'Beta 2')
    names = [('home', 'Home'), ('transport', 'Pick your ride'), ('wardrive', 'Wardrive'), ('report', 'Run report')]
    sw = 1.42 * inch; gap = 0.22 * inch; x0 = (W - (4 * sw + 3 * gap)) / 2; y = 1.55 * inch
    for i, (f, lab) in enumerate(names):
        p = os.path.join(SH, f + '.png'); im = PI.open(p); h = sw * im.height / im.width
        c.drawImage(p, x0 + i * (sw + gap), y, width=sw, height=h, mask='auto')
        c.setFont('Helvetica', 7.8); c.setFillColor(MUTE)
        c.drawCentredString(x0 + i * (sw + gap) + sw / 2, y - 14, lab)
    c.setFont('Helvetica', 7.4)
    c.drawCentredString(W / 2, 0.75 * inch, 'Printable guide. Screen pictures are example renderings of the interface; your screen will match the layout.')
    c.restoreState()


class Doc(BaseDocTemplate):
    def afterFlowable(self, f):
        if isinstance(f, H1):
            self.notify('TOCEntry', (0, f.toc_text, self.page))


doc = Doc(OUT, pagesize=letter, leftMargin=LM, rightMargin=RM, topMargin=TM, bottomMargin=BM,
          title='SKIrf Wardriver C5 CYD User Guide', author='SKIrf Labs', subject='User guide and start-up guide',
          creator='SKIrf Labs')
fr = Frame(LM, BM, W - LM - RM, H - TM - BM, id='f')
doc.addPageTemplates([PageTemplate('cover', [Frame(LM, BM, W - LM - RM, H - TM - BM)], onPage=on_cover),
                      PageTemplate('body', [fr], onPage=on_page)])

S = []
S += [NextPageTemplate('body'), PageBreak()]

# ---------------------------------------------------------------- contents
S.append(P('Contents', 'h1'))
toc = TableOfContents()
toc.levelStyles = [ParagraphStyle('t0', fontName='Helvetica-Bold', fontSize=9.6, leading=17, textColor=INK)]
toc.dotsMinLevel = -1
S += [toc, PageBreak()]

# ---------------------------------------------------------------- 1
S.append(h1('1. About this device'))
S.append(P('SKIrf Wardriver turns the NM-CYD-C5 (cheap yellow display) board into a pocket wardriver. With a GPS module fitted it '
           'listens for the Wi-Fi networks around you on <b>both 2.4 GHz and 5 GHz</b> and for <b>Bluetooth LE</b> devices, notes '
           'where you were when you heard each one, and saves the lot in the <b>WiGLE CSV</b> format that wardriving maps and '
           'leaderboards read. You can upload your runs to <b>WiGLE</b> and <b>WDGWars</b> straight from the board.'))
S.append(P('New in Beta 2: the board can also work in a <b>cluster</b>. As a <b>Core</b> it collects what several scanners find '
           'and logs it all with its own GPS; as a <b>Node</b> it scans and sends its finds to a Core. It speaks the same radio '
           'protocol as Piglet nodes, so it works with a Piglet cluster too (section 10).'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('What it records', 'h2'))
S += B(['<b>Wi-Fi networks</b> on 2.4 GHz and 5 GHz: network name (SSID), hardware address (BSSID), security, channel, '
        'frequency and signal strength.',
        '<b>Bluetooth LE devices</b>: address, name when it has one, manufacturer ID and signal strength.',
        '<b>Where and when</b>: latitude, longitude, altitude, accuracy and the GPS time for every row.'])
S.append(CondPageBreak(1.6 * inch))
S.append(P('How it works in one minute', 'h2'))
S.append(P('Every Wi-Fi access point sends a short <b>beacon</b> several times a second that says who it is, and many Bluetooth '
           'devices <b>advertise</b> themselves the same way. The board sweeps through every Wi-Fi channel on both bands and then '
           'listens for Bluetooth, over and over. Each new network or device is counted once per run and written to the log '
           'with your GPS position. If you later pass much closer to one (10 dB stronger), it is logged again so the map can '
           'place it better, but it is not counted twice.'))
S.append(P('How often it sweeps depends on the <b>ride</b> you pick: a car moves past networks quickly, so the Car profile sweeps '
           'every 2.5 seconds with short listening times; on foot it sweeps every 6 seconds and listens longer on every channel.'))
S.append(callout('important', 'Read this once',
                 'Wardriving records networks and devices that broadcast openly. It does not connect to them. Listening is '
                 'lawful in many places, but laws differ and you are responsible for following the laws where you are. Never '
                 'join networks you are not allowed to use, and do not use the logs to identify, follow or harass people. '
                 '<b>Do not look at or touch the screen while driving.</b>'))
S.append(callout('note', 'About Beta 2',
                 'This is a <b>beta</b>. It does what this guide describes, but expect rough edges and some behaviour to change in '
                 'later releases. This guide covers Beta 2 of 24 November 2026: everything in the updated Beta 1, plus the cluster '
                 '(Core / Node / Solo). Section 12 lists what to check if something does not behave as described, and the project '
                 'page explains how to report a problem.'))
S.append(PageBreak())

# ---------------------------------------------------------------- 2
S.append(h1('2. What you need'))
S.append(table([
    ['Item', 'Why', 'Notes'],
    ['NM-CYD-C5 board', 'Runs the software', 'ESP32-C5, 2.8 inch touch screen, microSD slot, USB-C. 8 MB or 16 MB flash both work.'],
    ['USB-C data cable', 'Flashing and power', 'Some cables only charge. If the computer does not see the board, try another cable.'],
    ['GPS module', '<b>Needed</b> (not on a Node). A run only scans with a fix', 'Any NMEA module at 9600 baud, for example an ATGM336H (GPS + BeiDou). Its TX goes to the board\'s IO4 by default; many boards need IO8 instead (see below).'],
    ['microSD card', 'Recommended. Holds your logs and saved keys', 'FAT32, 32 GB or smaller. Fit it before switching on. Settings &gt; Storage tests it and chooses where logs go; without a card, logs go to the board\'s flash (about 1.5 MB).'],
    ['Power in the car', 'Long runs', 'A car USB port or a power bank. The board has no battery.'],
    ['Passive buzzer', 'Optional: beeps', '+ to IO26, - to GND. Without one the board is silent.'],
    ['Phone or laptop', 'Optional: web portal', 'To download logs and save your Wi-Fi and API keys.'],
    ['WiGLE / WDGWars accounts', 'Optional: uploads', 'Free accounts at wigle.net and wdgwars.pl.'],
    ['More scanners', 'Optional: a cluster', 'Other boards running SKIrf Wardriver, or Piglet nodes, to use as Nodes (section 10).'],
], [0.2, 0.25, 0.55]))
S.append(CondPageBreak(1.6 * inch))
S.append(P('Fitting the GPS', 'h2'))
S.append(P('Connect the module\'s power and ground to the board, its <b>TX</b> to the board\'s <b>RX pin</b> (IO4) and, if it has '
           'one, its <b>RX</b> to the board\'s <b>TX pin</b> (IO5). The board finds the module at 9600, 38400 or 115200 baud and '
           'only listens to it. If the module\'s RX wire is connected too, the board sets ATGM336H-style (CASIC) modules to the right '
           'motion mode for your ride (portable, walking or vehicle), so the position keeps moving at walking speed; it does not save '
           'anything in the module. A module with only a TX wire works with the TX pin set to -1. Place the antenna where it can see '
           'the sky: on the dashboard, under the windscreen, or on top of a backpack, and away from other radios.'))
S.append(callout('tip', 'Different wiring?',
                 'On many NM-CYD-C5 boards the GPS connector\'s IO4 receives nothing. If the GPS screen says <b>NO DATA</b>, wire the '
                 'module\'s TX to <b>IO8</b> and its RX to <b>IO9</b>, open Settings &gt; GPS pins, pick the <b>8 / 9</b> preset and tap '
                 'SAVE. Other presets: 4 / 5, 4 / -1, 3 / -1, or set RX and TX with - and +. The board restarts with the new pins.'))
S.append(PageBreak())

# ---------------------------------------------------------------- 3
S.append(h1('3. Quick start'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('3.1 Get the firmware file', 'h2'))
S.append(P('Download <b>SKIrf_WARDRIVER_C5_CYD_Beta_2.bin</b> and <b>SHA256SUMS.txt</b> from the Releases page of the project '
           '(github.com/SKIrf26/WARDRIVER), or use the web flasher in a desktop browser. To check the download, compare its checksum '
           'with the line in SHA256SUMS.txt (optional but recommended):'))
S.append(table([['Computer', 'Command'],
                ['Windows (PowerShell)', '<font name="Courier">Get-FileHash .\\SKIrf_WARDRIVER_C5_CYD_Beta_2.bin -Algorithm SHA256</font>'],
                ['macOS or Linux', '<font name="Courier">shasum -a 256 -c SHA256SUMS.txt</font>']], [0.25, 0.75]))
S.append(CondPageBreak(1.6 * inch))
S.append(P('3.2 Flash it to the board', 'h2'))
S += N(['Install <b>Python 3</b> if you do not have it, then the flashing tool: <b>pip install esptool</b> (on Windows, '
        '<b>py -m pip install esptool</b>).',
        'Plug the board into the computer with the USB-C cable, using the <b>left</b> USB-C port.',
        'Find the port: on <b>Windows</b> it is a COM port in Device Manager (for example COM5); on <b>macOS</b> /dev/cu.usbserial... '
        '(list with ls /dev/cu.*); on <b>Linux</b> /dev/ttyUSB0 or /dev/ttyACM0.',
        'In a terminal, in the folder with the file, run (replace YOUR_PORT):'])
S.append(P('esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x0 SKIrf_WARDRIVER_C5_CYD_Beta_2.bin', 'code'))
S.append(Spacer(1, 6))
S.append(P('Wait for <b>Hash of data verified</b> and <b>Hard resetting</b>. The board restarts by itself.'))
S.append(callout('tip', 'If the computer cannot connect to the board',
                 'Use a USB-C <b>data</b> cable and try another USB port. Then unplug the cable, <b>hold the board\'s BOOT button</b>, '
                 'plug the cable back in, release BOOT and run the command again. If the connection is unreliable, add '
                 '<b>--baud 115200</b>. The middle USB-C port also works, but you must hold BOOT, tap RESET and release BOOT yourself.'))
S.append(callout('note', 'What flashing changes',
                 'Writing the full file replaces the software and <b>resets the settings saved in the board</b>: touch calibration, '
                 'theme, brightness, orientation, GPS pins, Save logs to, cluster role, Pro mode and your records, so set your GPS '
                 'pins again afterwards. Files on the microSD card, including your logs and the copy of your Wi-Fi and API keys, are '
                 'not touched.'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('3.3 Updating from Beta 1 and keeping your settings', 'h2'))
S.append(P('The release also has <b>SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin</b>. It holds only the application, so '
           'writing it over Beta 1 keeps the touch calibration, GPS pins, theme, records and the logs in the board\'s flash:'))
S.append(P('esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x10000 SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin', 'code'))
S.append(Spacer(1, 6))
S.append(P('Use it only on a board that already runs Beta 1 or Beta 2. On a new board, or if it does not start, write the full file at 0x0.'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('3.4 First start', 'h2'))
S += N(['<b>Touch calibration.</b> The screen says TOUCH CAL, "Tap the four corners". A marker appears in one corner at a time: '
        'tap each exactly (a stylus or fingernail tip works best). The board says "Cal saved" and restarts.',
        '<b>Boot screen.</b> Two vehicles drive past the SKIrf logo; <b>BETA 2</b> is shown under it.',
        '<b>Web portal.</b> For 60 seconds the board offers its own Wi-Fi hotspot for a phone or laptop (section 7); it stays '
        'open as long as the page is in use. Tap <b>SKIP</b> if you do not need it now.',
        '<b>Home.</b> You land on the radar with <b>START WARDRIVE</b> and <b>GPS</b>, <b>LOGS</b> and <b>SETTINGS</b> below.',
        '<b>Check the GPS.</b> Tap GPS. While it searches, SATELLITES shows used / in view (for example 0 / 14). Outdoors, FIX '
        'changes from SEARCH to LOCKED (or 3D LOCK with a precise fix). The first fix after power-up can take a few minutes. '
        'If FIX says NO DATA, see "Different wiring?" in section 2.'])
S.append(shots([('splash', 'Boot screen'), ('portal', 'Web portal (60 s)'), ('home', 'Home'), ('gps', 'GPS')]))
S.append(PageBreak())

# ---------------------------------------------------------------- 4
S.append(h1('4. Getting around'))
S.append(P('Everything starts at <b>Home</b>. Each screen has a title at the top left and a <b>BACK</b> or <b>HOME</b> button at the '
           'bottom left.'))
S.append(table([
    ['Screen', 'How to get there', 'What it is for'],
    ['Home', 'Start-up, or HOME on any screen', 'Radar, the START WARDRIVE button, GPS, LOGS, SETTINGS'],
    ['Pick your ride', 'Home &gt; START WARDRIVE', 'Choose Car, Moto or Walk/Bike'],
    ['Wardrive', 'Tap a ride', 'START and STOP a run, live counters'],
    ['Run report', 'After STOP', 'Totals for the run, personal best, lifetime totals'],
    ['GPS', 'Home &gt; GPS', 'Satellites, fix, position, speed, heading, compass'],
    ['Logs', 'Home &gt; LOGS, or Settings &gt; Logs', 'Select runs, upload to WiGLE or WDGWars, delete'],
    ['Cluster', 'Settings &gt; Cluster role', 'Solo, Core or Node, and the cluster status (section 10)'],
    ['Settings', 'Home &gt; SETTINGS', 'Display, connections, your data, advanced (section 8)'],
], [0.18, 0.32, 0.5]))
S.append(CondPageBreak(1.6 * inch))
S.append(P('Touch gestures', 'h2'))
S.append(table([
    ['Do this', 'To get this'],
    ['Tap', 'Press a button, pick a row. The screen is resistive: a firm tap with a fingertip, fingernail or stylus works best.'],
    ['Drag up or down on a list', 'Scroll the list (Settings, Theme, Logs, Choose network, About, WDGWars stats, Pro). A slim bar on the right shows where you are. A row is only picked when you lift your finger without dragging.'],
    ['Tap STOP, then TAP TO STOP', 'End a run. The second tap must come within 3 seconds, so a bump will not end your run.'],
    ['Press and hold an empty spot on Home for 3 s', 'Start touch calibration again'],
    ['Hold BOOT while plugging in', 'Start touch calibration again when touch is too far off to reach Settings'],
], [0.33, 0.67]))
S.append(CondPageBreak(1.6 * inch))
S.append(P('The status at the top right', 'h2'))
S.append(P('Most screens show the GPS status at the top right: a dot with a ring and the number of satellites in use. The dot is '
           '<b>green</b> when the GPS has a fix, <b>pale</b> when it sees satellites but has no fix yet, and <b>dim</b> when it hears '
           'nothing. While a run is recording, a <b>red dot blinks</b> beside it. Home shows the satellites and where logs go '
           '(<b>SD</b> for the card).'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('Home', 'h2'))
S.append(side('home', 'Home', [
    P('The <b>radar</b> sweeps all the time. While you record, every new network or device lands as a blip: the closer to the '
      'middle, the stronger the signal, and the colour shows the band (2.4 GHz, 5 GHz or Bluetooth). Blips fade after a while. '
      'The middle shows READY and the satellites, or the live total while recording.'),
    P('Your <b>ride</b> idles on the road below the radar. <b>START WARDRIVE</b> opens the ride picker; while a run is '
      'recording it takes you back to the dashboard.'),
    P('<b>GPS</b>, <b>LOGS</b> and <b>SETTINGS</b> open those screens.')]))
S.append(PageBreak())

# ---------------------------------------------------------------- 5
S.append(h1('5. Going wardriving'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('5.1 Before you set off', 'h2'))
S += B(['Fit the microSD card before switching on. Settings &gt; Storage shows it with a green dot, and TEST CARD checks it.',
        'Put the GPS antenna where it can see the sky and wait for a fix (the status dot turns green).',
        'Mount the board where a passenger can see it, or where you can glance at it when parked. Tap START before you drive off.',
        'Running a cluster? Set each unit\'s role first (section 10) and start the Core before the Nodes.'])
S.append(CondPageBreak(1.6 * inch))
S.append(P('5.2 Pick your ride', 'h2'))
S.append(side('transport', 'Pick your ride', [
    P('Tap <b>START WARDRIVE</b> on Home, then tap a ride. The ride sets how the board scans:'),
    table([
        ['Ride', 'Sweep', 'Scanning'],
        ['CAR', 'every 2.5 s', 'Short listening time per channel, passive Bluetooth. The slow 5 GHz radar (DFS) channels are skipped on two sweeps in three.'],
        ['MOTO', 'every 3.5 s', 'A little longer per channel, balanced Bluetooth, same DFS rule as Car.'],
        ['WALK / BIKE', 'every 6 s', 'Longest listening time, active Bluetooth, every channel on every sweep.'],
    ], [0.22, 0.2, 0.58]),
    P('Each ride needs a GPS fix with at least <b>4 satellites</b> (5 for Walk/Bike) before a sweep starts. The ride also '
      'picks the vehicle on screen and the letter in the log file name (C, M or W).')], width=1.6 * inch))
S.append(CondPageBreak(1.6 * inch))
S.append(P('5.3 The wardrive screen', 'h2'))
S.append(side('wardrive', 'Recording', [
    P('Tap <b>START</b>. The board beeps twice, opens a new log file and starts sweeping. Your ride drives along while you record '
      'and parks when you stop.'),
    table([
        ['Part', 'What it shows'],
        ['Big number', 'Unique networks and devices caught this run'],
        ['+N badge', 'New catches in the last sweep'],
        ['Status line', 'RECORDING and the run time, or why it is waiting (Waiting for a GPS fix, Waiting for more satellites). On a Core or Node it shows the cluster state (section 10).'],
        ['2.4 GHZ / 5 GHZ / BLUETOOTH', 'Unique count per band, new in the last sweep (+N), and a bar for each band\'s share'],
        ['GPS strip', 'Satellites, position and speed'],
    ], [0.34, 0.66])], width=1.6 * inch))
S.append(callout('note', 'Waiting for the GPS',
                 'While the GPS has no fix, or too few satellites, the radios stay idle and the status line says so. This keeps every '
                 'row in your log on the map. Scanning starts by itself as soon as the fix is good enough.'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('5.4 Stopping and the run report', 'h2'))
S.append(shots([('stop', 'First tap: TAP TO STOP'), ('report', 'Run report')], width=1.75 * inch))
S.append(P('Tap <b>STOP</b>: it turns amber and says <b>TAP TO STOP</b>. Tap again within 3 seconds to end the run; otherwise it '
           'goes back to STOP and the run carries on. The board writes the last rows, beeps, and shows the <b>Run report</b>:'))
S += B(['the unique total for the run, split into 2.4 GHz, 5 GHz and BLE,',
        'run time, distance travelled (from the GPS) and catch rate per minute,',
        '<b>NEW PERSONAL BEST</b> when you beat your best run, plus your best, lifetime total and number of runs,',
        'a line above DONE that says where the log went, for example <b>1,342 rows saved to microSD</b> (green), <b>... saved to '
        'board flash</b> (amber), <b>No log: the GPS had no fix</b>, or <b>Log NOT saved</b> (red); on a Node, <b>Node: sent N rows '
        'to the Core</b>. A run that logged nothing leaves no file.'])
S.append(P('Tap <b>DONE</b> to return. Your records are kept until you flash a new image.'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('5.5 Tips for big numbers', 'h2'))
S += B(['Pick the ride that matches your speed. Car on foot wastes time between sweeps; Walk/Bike in a car misses networks while it listens.',
        'Busy streets, apartment blocks and shopping areas give the most networks per minute. Slow traffic helps.',
        'Keep the board and GPS antenna high and near a window. Metal and tinted glass cut the signal.',
        'Use a microSD card: the board\'s own flash fills up after a few long runs.',
        'More scanners catch more: a Core with a few Nodes splits the channels between them (section 10).',
        'Upload after each session so your WiGLE and WDGWars totals stay current.'])
S.append(PageBreak())

# ---------------------------------------------------------------- 6
S.append(h1('6. Logs and uploads'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('6.1 The log files', 'h2'))
S.append(P('Every run makes a new file in the top folder of the microSD card or the board\'s flash, as set in Settings &gt; Storage '
           '(8.1). The file is opened before the radios start and kept open; rows are written after every sweep. The name tells you '
           'the ride and the GPS date and time the run started:'))
S.append(P('SKIrf_WD_C_20261017_183005.csv', 'code'))
S.append(Spacer(1, 6))
S.append(P('C is Car, M is Moto and W is Walk/Bike. A file is never added to: each run gets its own. The format is <b>WiGLE CSV 1.6</b> '
           '(Appendix B), which WiGLE and WDGWars accept as it is and any spreadsheet can open. In a cluster, only the Core writes '
           'a file; it holds everything the Nodes sent.'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('6.2 The Logs screen', 'h2'))
S.append(side('logs', 'Logs', [
    P('Home &gt; <b>LOGS</b> lists your runs, newest first, with an icon for the ride. It shows logs on the card and in the board\'s '
      'flash together; a run only in flash is tagged <b>FLASH</b>. The line at the top says how many there are and how many are '
      'selected. Drag to scroll.'),
    table([
        ['Button', 'What it does'],
        ['Tap a run', 'Select or unselect it (a tick appears)'],
        ['ALL / NONE', 'Select every run, or clear the selection'],
        ['WIGLE', 'Upload the selected runs to WiGLE (6.3)'],
        ['WDGW', 'Upload the selected runs to WDGWars (6.4)'],
        ['DELETE', 'Delete the selected runs: tap DELETE, then CONFIRM'],
        ['BACK', 'Return'],
    ], [0.3, 0.7])], width=1.6 * inch))
S.append(callout('note', 'Uploads need your home Wi-Fi',
                 'To upload, the board joins your home Wi-Fi (6.5) and needs your account keys, saved once in the web portal '
                 '(section 7). It cannot upload while a run is recording. A screen shows each file as it goes and the result at the '
                 'end; when something fails it says why (for example "Password rejected", "Can\'t look up api.wigle.net" or "401 '
                 'Unauthorized").'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('6.3 WiGLE', 'h2'))
S += N(['Make a free account at <b>wigle.net</b>. Open your <b>Account</b> page and find the <b>API Name</b> and <b>API Token</b> '
        '(these are not your login name and password).',
        'Open the web portal (section 7), go to the <b>Setup</b> tab, paste both into the <b>WiGLE</b> card and tap <b>SAVE</b>.',
        'On the board: LOGS, select runs, <b>WIGLE</b>. Or in the portal: <b>Upload</b> tab, WiGLE, then <b>START UPLOAD</b>.'])
S.append(CondPageBreak(1.6 * inch))
S.append(P('6.4 WDGWars', 'h2'))
S.append(P('WDGWars (wdgwars.pl) is a wardriving game with gangs and leaderboards.'))
S += N(['Copy the <b>API key</b> from your WDGWars profile.',
        'In the web portal\'s <b>Setup</b> tab, paste it into the <b>WDGWars</b> card and tap <b>SAVE</b>.',
        'On the board: LOGS, select runs, <b>WDGW</b>.',
        'Settings &gt; <b>WDGWars stats</b> loads your totals: player, gang, Wi-Fi, Bluetooth, aircraft and mesh counts, total, '
        'today and the last 7 days. <b>REFRESH</b> loads them again.'])
S.append(CondPageBreak(1.6 * inch))
S.append(P('6.5 Home Wi-Fi', 'h2'))
S.append(side('wifi', 'Settings > Wi-Fi', [
    P('Settings &gt; <b>Wi-Fi</b> shows the saved network and whether the board is connected.'),
    table([
        ['Button', 'What it does'],
        ['NETWORKS', 'Scan and list nearby networks with their signal. Tap one, type the password on the big-key keyboard, tap JOIN.'],
        ['CONNECT', 'Join the saved network now'],
        ['DISCONNECT', 'Leave it and stop reconnecting'],
    ], [0.28, 0.72]),
    P('While connected, the web portal page (section 7) is also on your home network: open http:// and the address shown here '
      '(<b>Portal: http://...</b>). The board keeps Wi-Fi on for 2 minutes after joining and as long as the page is open, and '
      'otherwise switches it off 20 seconds after you leave the Wi-Fi screens: the radio sits next to the GPS antenna and slows the '
      'fix while it is on. You can also save the network in the web portal (Setup tab).')], width=1.6 * inch))
S.append(PageBreak())

# ---------------------------------------------------------------- 7
S.append(h1('7. The web portal'))
S.append(side('portal', 'Hotspot screen', [
    P('For <b>60 seconds</b> after each start, and whenever you choose Settings &gt; <b>Web portal</b>, the board makes its own '
      'Wi-Fi hotspot. The ring counts down; <b>SKIP</b> closes it early. While a phone or laptop has the page open, the hotspot '
      'stays open. Starting a run closes it.'),
    P('1. On a phone or laptop, join the Wi-Fi called <b>SKIrf_WARDRIVER</b> (no password).'),
    P('2. Open a browser at <b>http://192.168.4.1</b> (not https).'),
    P('Or, while the board is on your home Wi-Fi (6.5), open the address shown on its Wi-Fi screen from any device on that network.'),
    P('The page takes the colours of the theme you picked on the board. The top shows your log count and size, how full the card '
      'is, the GPS, and your best run, lifetime total and number of runs.')], width=1.6 * inch))
S.append(shots([('portal_logs', 'Logs tab'), ('portal_upload', 'Upload tab'), ('portal_setup', 'Setup tab')], width=1.45 * inch))
S.append(table([
    ['Tab', 'What it does'],
    ['Logs', 'Your runs, newest first, with ride, date, time (UTC) and size; runs only in the board\'s flash say "board flash". Tap a run to select it; a bar at the bottom offers Upload, Zip (download the selected runs as one .zip) and delete. The arrow on a row downloads that run; Download all (.zip) downloads every run.'],
    ['Upload', 'Pick WiGLE, WDGWars or Both, and Selected or All logs, then START UPLOAD. The page tells you first if your home Wi-Fi or a key is missing. The board then closes the hotspot, joins your home Wi-Fi, uploads with progress on its screen and switches Wi-Fi off again; the phone loses the page, which is expected. Next time you open the portal, Last upload lists each file with OK, SKIP or the reason it failed.'],
    ['Setup', '<b>Cluster</b>: the unit\'s role (Solo / Core / Node), what nodes scan, the known nodes with a job for each, and Add a node by MAC (section 10). Then Home Wi-Fi, WiGLE (API name and token) and WDGWars (API key), each marked saved or not set; tap SAVE in each card. Storage shows how much of the card is used, Download run journal (a line per run: where it saved, rows, write errors), and Delete all logs.'],
    ['Done - back to the board', 'Closes the hotspot and returns the board to Home'],
], [0.24, 0.76]))
S.append(callout('important', 'The hotspot has no password',
                 'While the portal is up, anyone in range can join it and see, download or delete your logs. Tap SKIP when you do not '
                 'need it and do not open it in a crowded place. Saved passwords and keys are never sent to the page: their fields say '
                 '"saved - leave blank to keep". Keys are kept on the card and in the board.'))
S.append(callout('tip', 'Phone keeps dropping the hotspot',
                 'Some phones leave a Wi-Fi network that has no internet. Turn off "Wi-Fi assist" or "switch to mobile data" while '
                 'you use the portal, or use a laptop.'))
S.append(PageBreak())

# ---------------------------------------------------------------- 8
S.append(h1('8. Settings reference'))
S.append(side('settings', 'Settings', [
    P('Home &gt; <b>SETTINGS</b> is one list in four groups. Each row shows its current value on the right. Drag to scroll; '
      'tap a row to open it.')], width=1.6 * inch))
S.append(table([
    ['Setting', 'What it does'],
    ['<b>DISPLAY</b>', ''],
    ['Brightness', 'Drag the slider, or tap NIGHT, DAY or MAX'],
    ['Theme', 'Accent colour: Mint, Ice, Gold, Ember, Siren, Neon, Cobalt, Chrome, or WDGW (pink and cyan). All colours on screen are matched to it.'],
    ['Orientation', '0, 90, 180 or 270 degrees. A change asks for a new touch calibration.'],
    ['Touch calibration', 'Tap the four corner markers again; the board restarts'],
    ['<b>CONNECTIONS</b>', ''],
    ['Wi-Fi', 'Your home network for uploads (6.5)'],
    ['Web portal', 'Open the 60-second portal (section 7)'],
    ['Cluster role', 'Solo, Core or Node; what nodes scan; the cluster status (section 10). The value shows the role.'],
    ['GPS pins', 'RX and TX pins for the GPS module, with presets. SAVE restarts the board.'],
    ['<b>YOUR DATA</b>', ''],
    ['Logs', 'The Logs screen (6.2)'],
    ['Storage', 'Card status, card test and where logs are saved (8.1). The value says Card, Auto or Flash.'],
    ['WDGWars stats', 'Your WDGWars totals (6.4)'],
    ['<b>ADVANCED</b>', ''],
    ['Pro mode', 'The operator console (section 9)'],
    ['About &amp; safety', 'Photosensitivity notice and terms of use'],
], [0.25, 0.75]))
S.append(shots([('brightness', 'Brightness'), ('theme', 'Theme'), ('orientation', 'Orientation'), ('gpspins', 'GPS pins')]))
S.append(CondPageBreak(1.6 * inch))
S.append(P('8.1 Storage', 'h2'))
S.append(side('storage', 'Settings > Storage', [
    P('<b>microSD card</b>: a green or red dot, space used of the total, and the card clock. <b>Board flash</b>: how many logs are in '
      'the board\'s own flash and the space they use.'),
    table([
        ['Control', 'What it does'],
        ['SAVE LOGS TO', '<b>CARD</b>: the card only; a card problem stops logging and the run screen says LOG NOT SAVING. This is the default when a card is fitted. <b>AUTO</b>: the card, or the board\'s flash if the card fails. <b>FLASH</b>: the board\'s flash only (about 1.5 MB).'],
        ['TEST CARD', 'Writes 64 KB, reads it back and compares it, then writes again with Wi-Fi and Bluetooth on, the way a run does. Shows PASS with the speeds, or what failed.'],
        ['MOVE TO CARD', 'Copies logs from the board\'s flash to the card, checks every byte after re-mounting the card, and only then removes the flash copy. Says how many moved and why any stayed.'],
    ], [0.28, 0.72]),
    P('After a run, the line under the buttons shows where the last run\'s log went. The board never deletes a log from its flash by itself.')],
    width=1.6 * inch))
S.append(PageBreak())

# ---------------------------------------------------------------- 9
S.append(h1('9. Pro mode'))
S.append(side('pro', 'Pro mode', [
    P('Pro mode is a console for people who want to tune the scanner by hand. It switches the screens to a plain green-on-black '
      'look and adds the settings below. Turn it on from Settings &gt; <b>Pro mode</b>; tap a row to step through its values.'),
    callout('note', 'Pro mode is slower by default',
            'In Pro mode the <b>Sweep interval</b> replaces the ride\'s own (3, 5, 8 or 12 s; 8 s at first), so it sweeps less '
            'often than the Car profile. Set it to 3 s for driving.')], width=1.6 * inch))
S.append(table([
    ['Row', 'Values', 'What it does'],
    ['Wi-Fi scan', 'On / Off', 'Scan Wi-Fi'],
    ['BLE scan', 'On / Off', 'Scan Bluetooth LE'],
    ['BLE duty', 'Low / Bal / High', 'How much of each sweep goes to Bluetooth'],
    ['Sweep interval', '3 / 5 / 8 / 12 s', 'Time between sweeps'],
    ['Wi-Fi RSSI min / max', '-100 to -10 dBm', 'Only log Wi-Fi heard inside this window (weaker than min or stronger than max is ignored)'],
    ['BLE RSSI min / max', '-100 to -10 dBm', 'The same for Bluetooth'],
    ['GPS gate', 'Fix only / Always', 'Fix only: never sweep without a fix. (Every ride already waits for a fix with 4 or 5 satellites.)'],
    ['GPS accuracy', 'Off / HDOP 5 / HDOP 2 / 6 sats', 'Wait for a more precise fix before sweeping'],
    ['Skip open APs', 'Yes / No', 'Leave open (no password) networks out'],
    ['Dedupe BSSID', 'On / Off', 'On: never log a network twice in a run. Off: log it again when it is 10 dB stronger.'],
    ['Channels', 'All / 2.4 / 5 / 1-6-11', 'Which Wi-Fi channels to log'],
    ['Live session', 'Open', 'Sweeps, last sweep time, unique per band, CSV rows, RSSI range, GPS, radios and log file'],
    ['Exit Pro mode', '', 'Back to the normal screens. Your Pro settings are kept for next time.'],
], [0.22, 0.24, 0.54]))
S.append(P('On a Core, the RSSI windows also apply to what the Nodes send.', 'small'))
S.append(PageBreak())

# ---------------------------------------------------------------- 10
S.append(h1('10. Cluster: Core, Node and Solo'))
S.append(P('One board can only listen to one channel at a time. A <b>cluster</b> puts several scanners to work at once: one unit is '
           'the <b>Core</b> and the others are <b>Nodes</b>. The Core shares the channels out between the Nodes, each Node scans its '
           'share and sends what it finds to the Core, and the Core writes it all into one WiGLE log with its own GPS position.'))
S.append(table([
    ['Role', 'What the unit does', 'Needs'],
    ['Solo', 'The normal wardriver: scans, logs with its own GPS. The default; nothing changes until you pick another role.', 'GPS fix'],
    ['Core', 'Does not scan. Listens for Nodes, gives each its channels and job, and logs everything they send in one CSV, stamped with its own GPS. Rows that arrive while it has no fix are dropped.', 'GPS fix, card or flash for the log'],
    ['Node', 'Scans its share of the channels (2.4 and 5 GHz) and Bluetooth if asked, and sends each find to the Core. Writes no log of its own. Waits until a Core answers.', 'No GPS needed'],
], [0.12, 0.62, 0.26]))
S.append(CondPageBreak(1.6 * inch))
S.append(P('Who can be in the cluster', 'h2'))
S.append(P('The cluster uses ESP-NOW on <b>Wi-Fi channel 6</b>, with the frame layout Piglet uses (the "JCMK" mesh). So the members '
           'can be any mix of NM-CYD-C5 boards running SKIrf Wardriver Beta 2, other devices that speak this protocol, and '
           '<b>Piglet</b> nodes (XIAO ESP32-S3 / C5 / C6, PigletNode, T-Dongle C5). A CYD set to Core runs your Piglet nodes; a CYD set '
           'to Node joins a Piglet Core.'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('10.1 Set the role on the board', 'h2'))
S += N(['Stop any run. Open Settings &gt; <b>Cluster role</b> (the UNIT ROLE screen).',
        'Tap <b>Unit role</b> to step through Solo, Core and Node. It is saved at once and takes effect with the next run.',
        'On the Core, tap <b>Nodes scan</b> to choose what the Nodes do by default: Both (Wi-Fi and Bluetooth), Wi-Fi or BLE.',
        '<b>Cluster status</b> opens the CLUSTER screen (10.4).'])
S.append(CondPageBreak(4.6 * inch))
S.append(P('10.2 Set it from a phone', 'h2'))
S.append(side('portal_cluster', 'Portal: Cluster card', [
    P('In the web portal, the <b>Setup</b> tab starts with the <b>Cluster</b> card:'),
    table([
        ['Control', 'What it does'],
        ['Solo / Core / Node', 'The role of this unit'],
        ['Nodes scan', 'Both, Wi-Fi or BLE: the default job for Nodes (Core only)'],
        ['Known nodes', 'Every Node that has joined, by MAC, with its own job: Default, Both, Wi-Fi, BLE, or Remove'],
        ['Add a node by MAC', 'Type 12 hex digits to set a job for a Node before it joins'],
        ['SAVE', 'Saves it all; the role takes effect with the next run'],
    ], [0.34, 0.66]),
    P('Giving one Node Wi-Fi and another BLE is the same idea as <b>node.&lt;MAC&gt;=wifi|ble|both</b> in Piglet\'s config.')],
    width=1.45 * inch))
S.append(CondPageBreak(1.6 * inch))
S.append(P('10.3 Running a cluster', 'h2'))
S += N(['Set the roles. Put the Core where its GPS antenna can see the sky.',
        'Start the <b>Core</b> first: START WARDRIVE, pick the ride, START. Starting a run closes the web portal\'s hotspot; the '
        'cluster has the radio to itself on channel 6. The status line says <b>CORE: WAITING FOR NODES</b>, then <b>CORE: 2 NODES</b>.',
        'Start the <b>Nodes</b> (on a CYD Node: START WARDRIVE, ride, START). A Node says <b>SEARCHING FOR CORE</b> until the Core '
        'answers, then <b>NODE: LINKED</b> and <b>NODE: SCAN WI-FI</b> or <b>NODE: SCAN BLE</b> as it works.',
        'Drive. The Core\'s big number, band tiles and radar fill with what the Nodes find.',
        'Stop the Nodes and the Core as usual. The Core\'s Run report shows where its log went; a Node\'s says <b>Node: sent N rows '
        'to the Core</b>.'])
S.append(callout('note', 'How the channels are shared',
                 'The Core splits the channel list between the Nodes that have joined, the way Piglet does. With two Nodes, the first '
                 'covers 2.4 GHz and the lower 5 GHz channels, the second the rest of 5 GHz. A CYD Node sends only the channels it was '
                 'given. When a Node joins or leaves, the Core shares them out again.'))
S.append(CondPageBreak(3.2 * inch))
S.append(P('10.4 The CLUSTER screen', 'h2'))
S.append(table([
    ['Unit', 'What it shows'],
    ['Core, before a run', 'Starts with the next run, the Nodes scan setting, and the known nodes with their jobs'],
    ['Core, during a run', '<b>N nodes joined</b>. Up to four Nodes each get a line with the end of the MAC, the job, seconds since last heard and W / B counts (Wi-Fi and Bluetooth rows received). With more, two columns: green = heard in the last 15 s. At the bottom: rows logged, GPS fix or none, and rows dropped (no fix, or too busy).'],
    ['Node, during a run', '<b>Searching for a Core...</b> (start the Core first), or <b>Linked to Core</b> with its MAC, what it scans, rows sent (W / B), and queued / lost'],
    ['Solo', 'This unit works on its own'],
], [0.24, 0.76]))
S.append(callout('tip', 'Serial Monitor',
                 'Both ends print <b>Cluster:</b> lines at 115200 baud: the role and channel at run start, Nodes joining, and what was '
                 'sent. Add them to a bug report if a Node never joins.'))
S.append(PageBreak())

# ---------------------------------------------------------------- 11
S.append(h1('11. Care, safety and responsible use'))
S += B(['<b>Driving.</b> Do not look at or touch the screen while driving. Set up and tap START before you move, or let a passenger use it. '
        'Mount the board so it cannot block your view, an airbag or the controls.',
        '<b>Know the law where you are.</b> Listening to openly broadcast Wi-Fi and Bluetooth is lawful in many places, but rules differ. '
        'Never join networks you are not allowed to use.',
        '<b>Respect people.</b> A log is a list of devices, not of people. Do not use it to identify, follow or harass anyone, and think '
        'before sharing raw logs that show where you live or work.',
        '<b>Heat.</b> A board on a dashboard in the sun gets very hot. Keep it shaded and take it with you when you park.',
        '<b>Power.</b> Use a proper USB supply or power bank. The board has no battery.',
        '<b>Your keys.</b> Your Wi-Fi password and API keys are stored in a plain file on the microSD card. Keep the card safe; if it is '
        'lost, change the keys in your WiGLE and WDGWars accounts.',
        '<b>Keep the software up to date</b> by flashing new releases (3.2).'])
S.append(CondPageBreak(1.6 * inch))
S.append(P('Photosensitivity', 'h2'))
S.append(P('A very small percentage of people may experience seizures or blackouts when exposed to certain light patterns or '
           'flashing lights, including on screen displays. This device shows animated graphics, moving elements and colour '
           'changes. If you or anyone in your family has an epileptic condition, consult a physician before use. Stop '
           'immediately if you feel dizziness, altered vision, eye or muscle twitches, loss of awareness, disorientation, any '
           'involuntary movement or convulsions. Use in a well-lit area and take regular breaks.'))
S.append(callout('note', 'No warranty',
                 'SKIrf Wardriver is free software under the GNU General Public License v3 and comes with no warranty. You use it '
                 'at your own risk.'))
S.append(PageBreak())

# ---------------------------------------------------------------- 12
S.append(h1('12. Troubleshooting'))
S.append(P('The board prints helpful messages over USB: open any serial terminal at <b>115200 baud</b> on the port you flashed '
           'through. Every run start and stop is printed with the log file name.'))
S.append(table([
    ['What you see', 'What to try'],
    ['The computer does not see the board, or flashing fails', 'USB-C data cable, left port, another USB port. Hold BOOT while plugging in. Unplug a buzzer while flashing.'],
    ['Black screen', 'Unplug for 10 s and plug in again. Flash the full .bin again at 0x0.'],
    ['Red and blue swapped everywhere', 'Your panel differs: build from source with SKIRF_PANEL_BGR 0 (docs/BUILDING.md) and please report it.'],
    ['Taps land beside the target', 'Settings &gt; Touch calibration. Cannot reach it? Hold BOOT while plugging in, or hold an empty spot on Home for 3 s.'],
    ['Waiting for a GPS fix, for a long time', 'Open GPS. FIX says SEARCH and SATELLITES shows 0 / 14 (used / in view): go outdoors and wait. 0 in view: check the antenna. FIX says NO DATA: check wiring, try IO8 / IO9 with the 8 / 9 preset (section 2). BAD BAUD: the board tries other speeds by itself; check for a loose wire. "Wi-Fi on: slows the fix": leave the Wi-Fi screens; Wi-Fi turns off after 20 s. Unplug the board for a few seconds to restart the module too.'],
    ['The position or speed freezes, or comes in bursts', 'Under HDOP the GPS screen shows Fix % and "Moved N sec ago". Fix % low: the module is losing the fix (sky view, nearby radios). Moved climbing while you walk: connect the module\'s RX to the board\'s TX pin so the board can set its walking mode.'],
    ['Waiting for more satellites', 'The fix is there but weak. Give the antenna a clearer view. In Pro mode set GPS accuracy to Off.'],
    ['Few networks', 'Check the ride matches your speed. In Pro mode check Wi-Fi/BLE scan On, Channels All, Skip open APs No, wide RSSI windows, Sweep interval 3 s.'],
    ['Settings &gt; Storage shows a red dot for the card', 'The card was not found: fit it before switching on, use FAT32 (32 GB or smaller), try another card. TEST CARD says what fails.'],
    ['Run report says "saved to board flash" or "Log NOT saved"', 'Run TEST CARD. Logs in flash still show in Logs and the portal and upload normally; MOVE TO CARD copies them over. The portal\'s Setup tab can download the run journal, which says what failed.'],
    ['Cannot reach the web portal', 'It is up for 60 s unless the page is open, and closes when a run starts. Join SKIrf_WARDRIVER, open http://192.168.4.1 (not https), turn off Wi-Fi assist on the phone.'],
    ['Choose network shows an error, or Connect failed', 'The screen gives the reason: Network not found (name, range), Password rejected, No answer from the router, or Wi-Fi did not start.'],
    ['"No internet WiFi" when uploading', 'Save your home Wi-Fi (6.5) and be in range of it. Stop any run first.'],
    ['"No API key" when uploading', 'Save your WDGWars key in the web portal. For WiGLE use the API Name and API Token, not your password.'],
    ['An upload fails', 'The board\'s last upload screen and the portal\'s Upload tab give the reason: 401 / 403 is a wrong key; "Can\'t look up" means the network has no internet; "Secure connection failed" with the memory left helps a bug report.'],
    ['Node stays on SEARCHING FOR CORE', 'Start the Core first and check its role is Core. Keep the units within a few metres for the first test. A Piglet Core must be on its default channel 6. Check both Serial Monitors for Cluster: lines.'],
    ['Core says CORE NO GPS or rows dropped (no fix)', 'The Core logs only with a fix: give its antenna a clear view. Nodes need no GPS.'],
    ['CLUSTER RADIO FAILED on the run screen', 'Stop the run and start it again. If it repeats, restart the board and send the Serial Monitor output.'],
    ['No sound', 'Fit a passive buzzer: + to IO26, - to GND.'],
    ['Start again from scratch', 'Flash the full .bin again at 0x0: this resets the saved settings. Delete logs from the Logs screen or the portal.'],
], [0.34, 0.66]))
S.append(P('Still stuck? Open an issue on the project page with the <b>Bug report</b> form. Include the release shown on the boot '
           'screen, what you did, and what the Serial Monitor printed.'))
S.append(PageBreak())

# ---------------------------------------------------------------- QR card
S.append(h1('Quick-reference card'))
S.append(P('Cut out or fold this page and keep it with the board.', 'small'))
def card(t, b): return [Paragraph('<b>%s</b>' % t, ss['cell']), Paragraph(b, ss['cell'])]
cells = [
    [card('START A RUN', 'Home: START WARDRIVE. Tap your ride. Tap START. Wait for the GPS fix.'),
     card('STOP A RUN', 'Tap STOP, then TAP TO STOP within 3 s. The Run report follows.'),
     card('RIDES', 'CAR 2.5 s sweeps<br/>MOTO 3.5 s<br/>WALK/BIKE 6 s, every channel')],
    [card('STATUS DOT', 'Green: GPS fix. Pale: satellites, no fix. Red blinking: recording.'),
     card('LOGS', 'Home: LOGS. Tap runs, ALL, WIGLE, WDGW. DELETE then CONFIRM.'),
     card('WEB PORTAL', 'Join SKIrf_WARDRIVER.<br/>Open http://192.168.4.1<br/>Logs, Upload and Setup tabs')],
    [card('UPLOAD KEYS', 'WiGLE: API Name + Token from your account page. WDGWars: API key from your profile. Save in the portal.'),
     card('RECALIBRATE', 'Settings &gt; Touch calibration, hold an empty spot on Home 3 s, or hold BOOT at power-on.'),
     card('GPS PINS', 'Default RX 4, TX 5. NO DATA? Try IO8 / IO9, preset 8 / 9. Set again after a full flash.')],
    [card('CLUSTER', 'Settings &gt; Cluster role: Solo / Core / Node. Core needs GPS, Nodes do not. Start the Core first. Channel 6.'),
     card('FLASHING', 'Left USB-C port.<br/>Full: write-flash 0x0 the .bin<br/>Keep settings: APP-ONLY at 0x10000'),
     card('STORAGE', 'Settings &gt; Storage: TEST CARD, Save logs to Card / Auto / Flash, Move to card. Section 12.')],
]
tw = W - LM - RM
qt = Table([[c for c in r] for r in cells], colWidths=[tw / 3] * 3, rowHeights=[1.25 * inch] * 4)
qt.setStyle(TableStyle([('BOX', (0, 0), (-1, -1), 1.2, ACC), ('INNERGRID', (0, 0), (-1, -1), 0.6, ACC),
                        ('VALIGN', (0, 0), (-1, -1), 'TOP'), ('LEFTPADDING', (0, 0), (-1, -1), 8),
                        ('TOPPADDING', (0, 0), (-1, -1), 8), ('BACKGROUND', (0, 0), (-1, -1), colors.HexColor('#FFFBF5'))]))
S += [Spacer(1, 6), qt, PageBreak()]

# ---------------------------------------------------------------- glossary
S.append(h1('Glossary'))
S.append(table([
    ['Term', 'Meaning'],
    ['Wardriving', 'Moving around and recording the wireless networks you can hear, with their position, to map them.'],
    ['SSID', 'The name of a Wi-Fi network.'],
    ['BSSID / MAC', 'The hardware address of an access point or device. The first half identifies the maker.'],
    ['Beacon', 'The short message an access point broadcasts several times a second to say it is there.'],
    ['BLE', 'Bluetooth Low Energy: the kind of Bluetooth used by watches, trackers, speakers and sensors.'],
    ['RSSI / dBm', 'Signal strength. -40 is very strong, -90 is very weak.'],
    ['Sweep', 'One pass over every Wi-Fi channel on both bands, then Bluetooth.'],
    ['Dwell', 'How long the board listens on each channel during a sweep.'],
    ['DFS channels', '5 GHz channels shared with radar. The board must listen passively there, which is slow.'],
    ['Unique', 'Counted once per run, however often it is heard.'],
    ['Fix', 'When the GPS knows where it is. HDOP is a measure of how precise the fix is (lower is better).'],
    ['Cluster', 'Several scanners working together: one Core and one or more Nodes (section 10).'],
    ['Core / Node', 'The Core logs with its GPS what the Nodes find; a Node scans and sends its finds to the Core.'],
    ['ESP-NOW', 'A short-range radio link between Espressif chips that needs no Wi-Fi network. The cluster uses it on channel 6.'],
    ['Piglet', 'A wardriving firmware for small ESP32 boards whose nodes use the same cluster protocol.'],
    ['WiGLE', 'A worldwide map of wireless networks built from uploads by wardrivers (wigle.net).'],
    ['WDGWars', 'A wardriving game with gangs and leaderboards (wdgwars.pl).'],
    ['Web portal', 'The page the board serves on its own hotspot, for 60 seconds or while it is in use.'],
], [0.22, 0.78]))
S.append(PageBreak())

# ---------------------------------------------------------------- appendix
S.append(h1('Appendix A. Technical summary'))
S.append(table([
    ['Item', 'Detail'],
    ['Board', 'NM-CYD-C5 (RockBase / NMTech), ESP32-C5'],
    ['Display', '2.8 inch ST7789, 240 x 320, SPI (SCK 6, MOSI 7, MISO 2, CS 23, DC 24), backlight IO25'],
    ['Touch', 'XPT2046 resistive, CS IO1, shares the SPI bus'],
    ['Radios', 'Wi-Fi 2.4 GHz + 5 GHz (country US by default: 5 GHz up to channel 165), Bluetooth LE'],
    ['Scanning', 'ESP-IDF scan with per-ride channel dwell; asynchronous BLE scan; unique table of 16,384 entries in PSRAM (4,096 without PSRAM)'],
    ['GPS', 'NMEA at 9600 baud on RX IO4 / TX IO5 by default (IO8 / IO9 preset); read by a background task into a 16 KB PSRAM buffer; GGA / RMC from any talker (GP, GN, BD, ...); CASIC $PCAS11 motion mode set per ride when TX is wired; 9600, 38400 and 115200 baud found automatically'],
    ['Storage', 'microSD (FAT32, CS IO10, shared SPI bus) or LittleFS on the board\'s flash (about 1.5 MB); Card / Auto / Flash in Settings &gt; Storage'],
    ['Log format', 'WiGLE CSV 1.6, one file per run, file kept open for the run, rows buffered in PSRAM and written after every sweep; run journal SKIrf_runlog.txt'],
    ['Cluster', 'ESP-NOW on Wi-Fi channel 6, Piglet-compatible JCMK frames (core request / reply, heartbeat, Wi-Fi and BLE rows, config); channel table of 40 entries (2.4 + 5 GHz) shared between Nodes; roles saved in NVS ("skirf_mesh")'],
    ['Web portal', 'Open hotspot SKIrf_WARDRIVER, http://192.168.4.1, one page with a JSON API; 60 s or while in use'],
    ['Uploads', 'WiGLE (api.wigle.net) and WDGWars (wdgwars.pl) over HTTPS; TLS buffers in PSRAM'],
    ['Sound', 'Optional passive buzzer on IO26'],
    ['Software', 'Firmware image for the ESP32-C5, SKIrf Wardriver Beta 2 (0.2.0-beta.2)'],
], [0.2, 0.8]))
S.append(PageBreak())
S.append(CondPageBreak(1.6 * inch))
S.append(P('Appendix B. Log columns', 'h2'))
S.append(P('Each file starts with a WiGLE pre-header line (app release, model, device) and then this header row:'))
S.append(table([
    ['Column', 'Contents'],
    ['MAC', 'Hardware address of the network or device'],
    ['SSID', 'Network name, or Bluetooth name when it has one'],
    ['AuthMode', 'Security, for example [WPA2-PSK-CCMP][ESS]; Misc [LE] for Bluetooth'],
    ['FirstSeen', 'GPS date and time (UTC)'],
    ['Channel, Frequency', 'Wi-Fi channel and its frequency in MHz (blank for Bluetooth)'],
    ['RSSI', 'Signal strength in dBm'],
    ['CurrentLatitude, CurrentLongitude, AltitudeMeters', 'Where you were (on a Core: where the Core was)'],
    ['AccuracyMeters', 'Estimated from the GPS HDOP'],
    ['RCOIs, MfgrId', 'Roaming IDs (blank) and the Bluetooth manufacturer ID'],
    ['Type', 'WIFI or BLE'],
], [0.4, 0.6]))
S.append(Spacer(1, 10))

S.append(h1('Appendix C. SKIrf Wardriver for Android'))
S.append(P('No board with you? The Android app is a phone-only wardriver. It uses the phone\'s own Wi-Fi, Bluetooth LE, classic '
           'Bluetooth, cell radio and GPS, writes the same WiGLE CSV logs as the board (same columns, same cleaning, UTC times), and '
           'uploads to WiGLE and WDGWars. It needs Android 8.0 or newer. (Phones cannot use ESP-NOW, so the app is not a cluster member.)'))
S.append(CondPageBreak(1.6 * inch))
S.append(P('Install', 'h2'))
S += N(['Download <b>SKIrf_Wardriver_1.0_Beta_1.apk</b> from the Releases page on GitHub or from the web flasher, and check it '
        'against SHA256SUMS.txt.',
        'Open it on the phone and allow installs from that app when Android asks. Play Protect may say it does not recognise the '
        'app: tap <b>More details &gt; Install anyway</b>.',
        'Open SKIrf Wardriver, tap <b>Get started</b> and allow Location (choose Precise), Nearby devices and Notifications.',
        'Add your WiGLE API name and token and your WDGWars key in Settings &gt; Uploads, and tap <b>Test</b>.'])
S.append(callout('tip', 'Unlock more Wi-Fi scans',
                 'Android gives an app about 4 Wi-Fi scans every 2 minutes, which misses many networks at driving speed. In Settings '
                 '&gt; About phone tap Build number 7 times, then turn off <b>Developer options &gt; Wi-Fi scan throttling</b>. The app '
                 'shows a yellow banner when Android is limiting it, and Settings &gt; Phone has the same steps. Also allow <b>Don\'t let '
                 'Android pause scanning</b> there.'))
S.append(CondPageBreak(2.2 * inch))
S.append(CondPageBreak(1.6 * inch))
S.append(P('Screens', 'h2'))
S.append(table([
    ['Screen', 'What it shows'],
    ['Drive', 'Start / stop, run time, distance, rows saved, counts for Wi-Fi, Bluetooth LE, Bluetooth and cell towers, new-to-you, finds per minute, band and security split, radio status, live finds'],
    ['Map', 'Dark street map (OpenStreetMap) with your route and a dot per find; follow, fit, zoom, hide a type; opens saved logs'],
    ['GPS', 'Fix state, coordinates (copy or open in maps), speed, altitude, heading, accuracy, satellite sky plot and signal bars'],
    ['Logs', 'WiGLE and WDGWars stats, Upload new logs, and each log with row counts: upload, map, share, save to Downloads, delete'],
    ['Settings', 'Scanning, logging, GPS and units, during a run, uploads, theme, phone settings, your data, about'],
], [0.2, 0.8]))
S.append(P('Logs live in the app\'s own folder (Android/data/com.skirf.wardriver/files/logs). Use <b>Save to Downloads</b> or '
           '<b>Share</b> to copy them off the phone: uninstalling the app deletes that folder. The app keeps scanning with the screen '
           'off and shows a notification with a Stop button. Do not handle the phone while driving: start the run before you set off.'))

doc.multiBuild(S)
