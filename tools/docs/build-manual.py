"""Genera la edición navegable a partir de MANUAL.md. Requiere markdown-it-py."""

import argparse
from html import escape
from pathlib import Path
import re
from string import Template
import struct
from urllib.parse import unquote

from markdown_it import MarkdownIt


ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "docs" / "manual" / "index.html"
TEMPLATE = Path(__file__).with_name("manual.html")
MARKDOWN = MarkdownIt("commonmark", {"html": False}).enable("table")


def anchor(title):
    return re.sub(r"[^\w\- ]", "", title.lower()).replace(" ", "-")


def local_media(url):
    source = ROOT / url
    relative = source.relative_to(OUTPUT.parent)
    if not source.is_file():
        raise ValueError(f"Falta el recurso {url}")
    return relative.as_posix()


def image_paragraph(tokens, index):
    if tokens[index].type != "paragraph_open" or tokens[index].level != 0:
        return None
    children = tokens[index + 1].children
    if len(children) == 1 and children[0].type == "image":
        return children[0], None
    if [child.type for child in children] == ["link_open", "image", "link_close"]:
        link, image, _ = children
        gif = link.attrGet("href")
        if gif.startswith("docs/manual/media/") and gif.endswith(".gif"):
            return image, gif
    return None


def figure(image, gif, caption, eager):
    source = image.attrGet("src")
    url = escape(local_media(source), quote=True)
    alt = escape(image.content, quote=True)
    with (ROOT / source).open("rb") as file:
        width, height = struct.unpack(">II", file.read(24)[16:24])
    loading = "eager" if eager else "lazy"
    poster = (f'<img src="{url}" width="{width}" height="{height}" '
              f'alt="{alt}" loading="{loading}" decoding="async">')

    if gif:
        gif_url = escape(local_media(gif), quote=True)
        label = escape(Path(source).stem, quote=True)
        markup = (
            f'<figure class="demo" data-gif="{gif_url}">{poster}'
            f'<div class="demo-actions">'
            f'<button type="button" aria-label="Reproducir GIF: {label}" hidden>Reproducir GIF</button>'
            f'<a href="{gif_url}">Abrir GIF</a></div>'
        )
    else:
        markup = f'<figure><a class="still" href="{url}" aria-label="Ampliar: {alt}">{poster}</a>'
    return f"{markup}{caption}</figure>\n"


def render(tokens, eager=False):
    """Give standalone screenshots and linked GIF posters semantic figures."""
    output = []
    start = index = 0
    while index < len(tokens):
        media = image_paragraph(tokens, index)
        if media is None:
            index += 1
            continue
        output.append(MARKDOWN.renderer.render(tokens[start:index], MARKDOWN.options, {}))
        index += 3
        caption = ""
        if index + 2 < len(tokens) and tokens[index].type == "paragraph_open":
            children = tokens[index + 1].children
            if children and children[0].type == "em_open" and children[-1].type == "em_close":
                text = MARKDOWN.renderer.renderInline(children[1:-1], MARKDOWN.options, {})
                caption = f"<figcaption>{text}</figcaption>"
                index += 3
        output.append(figure(*media, caption, eager))
        start = index
    output.append(MARKDOWN.renderer.render(tokens[start:], MARKDOWN.options, {}))
    return "".join(output)


def build():
    tokens = MARKDOWN.parse((ROOT / "MANUAL.md").read_text(encoding="utf-8"))
    chapters = []
    anchors = set()
    for index, token in enumerate(tokens):
        if token.type == "heading_open":
            title = tokens[index + 1].content
            identifier = anchor(title)
            if identifier in anchors:
                raise ValueError(f"Encabezado duplicado: {title}")
            anchors.add(identifier)
            token.attrSet("id", identifier)
            if token.tag == "h2":
                chapters.append((index, title, identifier))
    for token in tokens:
        for child in token.children or ():
            if child.type == "link_open":
                href = child.attrGet("href")
                if href.startswith("#") and unquote(href[1:]) not in anchors:
                    raise ValueError(f"El enlace {href} no tiene un encabezado")

    preamble = tokens[:chapters[0][0]]
    cover = next(i for i in range(len(preamble)) if image_paragraph(preamble, i))
    nav = []
    body = []
    for number, (index, title, identifier) in enumerate(chapters, 1):
        end = chapters[number][0] if number < len(chapters) else len(tokens)
        nav.append(f'<li><a href="#{identifier}"><span>{number:02}</span>{escape(title)}</a></li>')
        body.append(
            f'<section class="chapter" aria-labelledby="{identifier}">\n'
            f'<p class="chapter-number">Capítulo {number:02}</p>\n'
            f'{render(tokens[index:end])}</section>\n'
        )
    html = Template(TEMPLATE.read_text(encoding="utf-8")).substitute(
        lead=render(preamble[:cover]),
        cover=render(preamble[cover:cover + 3], eager=True),
        intro=render(preamble[cover + 3:]),
        contents="\n".join(nav),
        chapters="\n".join(body),
    )
    return html


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Comprueba que el HTML está actualizado.")
    args = parser.parse_args()
    html = build()
    if args.check:
        if not OUTPUT.exists() or OUTPUT.read_text(encoding="utf-8") != html:
            parser.exit(1, "El manual HTML no está actualizado. Ejecuta build-manual.py.\n")
        print("Manual HTML actualizado.")
    else:
        OUTPUT.write_text(html, encoding="utf-8", newline="\n")
