#!/usr/bin/env python3
"""Turns docs/devlog.md into the website's devlog page.

    python3 scripts/devlog_page.py docs/devlog.md site/devlog.html _site/devlog.html

The template (site/devlog.html) holds the page around the entries; its
<!-- ENTRIES --> line is replaced with them. Only the bit of Markdown the
devlog uses is understood: "## YYYY-MM-DD: title" headings, paragraphs,
"- " lists, **bold**, `code` and [links](url). A line such as
<!-- picture: menu.png --> under a heading adds that screenshot from img/
to the entry; GitHub does not show these comments.
"""
import html
import re
import sys
from datetime import date

MONTHS = ["January", "February", "March", "April", "May", "June", "July",
          "August", "September", "October", "November", "December"]


def inline(text):
    """Escapes text and applies the inline Markdown the devlog uses."""
    codes = []

    def keep_code(m):
        codes.append("<code>" + html.escape(m.group(1)) + "</code>")
        return "\x00%d\x00" % (len(codes) - 1)

    text = re.sub(r"`([^`]+)`", keep_code, text)
    text = html.escape(text, quote=False)
    text = re.sub(r"\[([^\]]+)\]\(([^)\s]+)\)",
                  lambda m: '<a href="%s">%s</a>' % (html.escape(m.group(2)), m.group(1)), text)
    text = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", text)
    return re.sub("\x00(\\d+)\x00", lambda m: codes[int(m.group(1))], text)


def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


def parse(markdown):
    """Returns the entries as (date, title, pictures, blocks), newest first."""
    entries = []
    for chunk in re.split(r"^## ", markdown, flags=re.M)[1:]:
        lines = chunk.split("\n")
        when, _, title = lines[0].partition(": ")
        pictures, body = [], []
        for line in lines[1:]:
            m = re.fullmatch(r"\s*<!--\s*picture:\s*(\S+)\s*-->\s*", line)
            if m:
                pictures.append(m.group(1))
            else:
                body.append(line)
        blocks = [b for b in re.split(r"\n\s*\n", "\n".join(body).strip()) if b.strip()]
        entries.append((date.fromisoformat(when.strip()), title.strip(), pictures, blocks))
    return entries


def render_block(block):
    lines = block.split("\n")
    if all(l.startswith("- ") or l.startswith("  ") for l in lines) and lines[0].startswith("- "):
        items, current = [], []
        for l in lines:
            if l.startswith("- ") and current:
                items.append(" ".join(current))
                current = []
            current.append(l[2:].strip() if l.startswith("- ") else l.strip())
        items.append(" ".join(current))
        return "<ul>" + "".join("<li>%s</li>" % inline(i) for i in items) + "</ul>"
    return "<p>%s</p>" % inline(" ".join(l.strip() for l in lines))


def render(entries):
    out, month = [], None
    for i, (when, title, pictures, blocks) in enumerate(entries):
        if (when.year, when.month) != month:
            month = (when.year, when.month)
            out.append('<h2 class="month"><span>%s %d</span></h2>' % (MONTHS[when.month - 1], when.year))
        anchor = "%s-%s" % (when.isoformat(), slug(title))
        side = "left" if i % 2 else "right"
        figures = "".join(
            '<figure class="polaroid log-pic %s"><img src="img/%s" alt="" loading="lazy" width="1280" height="720"></figure>'
            % (side, html.escape(p)) for p in pictures)
        out.append(
            '<article class="entry" id="%s">'
            '<a class="stamp" href="#%s"><b>%d</b>%s</a>'
            '<div class="entry-card">%s<h3>%s</h3>%s</div>'
            '</article>'
            % (anchor, anchor, when.day, MONTHS[when.month - 1][:3], figures, inline(title),
               "".join(render_block(b) for b in blocks)))
    return "\n".join(out)


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: devlog_page.py DEVLOG.md TEMPLATE.html OUT.html")
    source, template, target = sys.argv[1:]
    with open(source, encoding="utf-8") as f:
        entries = parse(f.read())
    with open(template, encoding="utf-8") as f:
        page = f.read()
    if "<!-- ENTRIES -->" not in page:
        sys.exit("the template has no <!-- ENTRIES --> line")
    page = page.replace("<!-- ENTRIES -->", render(entries))
    page = page.replace("<!-- COUNT -->", str(len(entries)))
    with open(target, "w", encoding="utf-8", newline="\n") as f:
        f.write(page)
    print("wrote %d entries to %s" % (len(entries), target))


if __name__ == "__main__":
    main()
