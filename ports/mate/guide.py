#!/usr/bin/python3
"""Read the installed English MATE DocBook guide in GTK 3."""
from pathlib import Path
from xml.etree import ElementTree as ET

import gi
gi.require_version('Gtk', '3.0')
gi.require_version('GdkPixbuf', '2.0')
from gi.repository import GdkPixbuf, GLib, Gtk, Pango

BOOK = Path('/usr/share/help/C/mate-user-guide')
XML_ID = '{http://www.w3.org/XML/1998/namespace}id'


def load(name):
    # The book lists its chapters in reading order, and the dconf chapter
    # includes a separate reference. Resolve only files beside the index.
    root = ET.parse(BOOK / Path(name).name).getroot()
    for node in root.iter():
        node.tag = node.tag.split('}')[-1]
    for node in root.findall('.//include'):
        node.append(load(node.get('href')))
    return root


def title(node):
    return ' '.join((node.findtext('info/title') or node.findtext('title') or '').split())


def inline(node, refs):
    if node.tag in ('indexterm', 'remark'):
        return ''
    if node.tag == 'xref':
        return refs.get(node.get('linkend')) or node.get('linkend')
    if node.tag in ('menuchoice', 'keycombo'):
        sep = ' → ' if node.tag == 'menuchoice' else '+'
        return sep.join(inline(child, refs) for child in node)
    text = (node.text or '') + ''.join(inline(child, refs) + (child.tail or '') for child in node)
    return ' '.join(text.split())


def paragraphs(node, refs, prefix=''):
    if node.tag in ('indexterm', 'title', 'info', 'remark'):
        return
    if title(node):
        yield 'heading', title(node)
    if node.tag in ('screen', 'programlisting', 'literallayout', 'synopsis'):
        yield 'code', ''.join(node.itertext()).strip()
    elif node.tag in ('term', 'glossterm'):
        yield 'bold', inline(node, refs)
    elif node.tag == 'row':
        yield 'body', '  •  '.join(inline(item, refs) for item in node)
    elif node.tag == 'mediaobject':
        yield 'image', node.find('imageobject/imagedata').get('fileref')
    elif node.tag == 'para':
        # A paragraph may contain lists, figures or code between text runs.
        text = prefix + (node.text or '')
        for child in node:
            if child.tag in ('itemizedlist', 'orderedlist', 'figure', 'note', 'variablelist', 'screen'):
                if text.strip():
                    yield 'body', ' '.join(text.split())
                yield from paragraphs(child, refs)
                text = ''
            else:
                text += inline(child, refs)
            text += child.tail or ''
        if text.strip():
            yield 'body', ' '.join(text.split())
    else:
        if node.tag in ('tip', 'note', 'warning', 'caution'):
            yield 'bold', node.tag.capitalize()
        for i, child in enumerate(node, 1):
            if node.tag == 'itemizedlist':
                prefix = '•  '
            if node.tag in ('procedure', 'orderedlist'):
                prefix = f'{i}.  '
            yield from paragraphs(child, refs, prefix)
            prefix = ''


def window():
    book = load('index.docbook')
    refs = {node.get(XML_ID): title(node) for node in book.iter() if XML_ID in node.attrib}
    topics = Gtk.TreeStore(str, object)

    def add(parent, node):
        row = topics.append(parent, [title(node), node])
        for section in node.findall('section') + node.findall('include/section'):
            add(row, section)

    for part in book.findall('include'):
        add(None, part[0])
    topics.append(None, ['About this guide', book.find('info')])
    tree = Gtk.TreeView(model=topics, headers_visible=False, search_column=0)
    label = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END, ypad=6)
    tree.append_column(Gtk.TreeViewColumn('Contents', label, text=0))
    tree.set_tooltip_column(0)
    text = Gtk.TextView(editable=False, cursor_visible=False, wrap_mode=Gtk.WrapMode.WORD_CHAR,
                        left_margin=20, right_margin=20, top_margin=12, bottom_margin=18,
                        pixels_below_lines=8)
    buffer = text.get_buffer()
    buffer.create_tag('body')
    buffer.create_tag('heading', weight=Pango.Weight.BOLD, scale=1.3, pixels_above_lines=10)
    buffer.create_tag('bold', weight=Pango.Weight.BOLD)
    buffer.create_tag('code', family='monospace')

    def show(selection):
        model, row = selection.get_selected()
        if row is None:
            return
        page = model[row][1]
        buffer.set_text('')
        if page.tag == 'info':
            buffer.insert_with_tags_by_name(buffer.get_end_iter(), title(book) + '\n', 'heading')
            pages = [page.find('abstract'), page.find('include')]
        else:
            pages = [page]
        for section in pages:
            for style, value in paragraphs(section, refs):
                if style == 'image':
                    path = BOOK / 'figures' / Path(value).name
                    try:
                        pixbuf = GdkPixbuf.Pixbuf.new_from_file(str(path))
                    except GLib.Error:
                        continue
                    if pixbuf.get_width() > 490:
                        height = pixbuf.get_height() * 490 // pixbuf.get_width()
                        pixbuf = pixbuf.scale_simple(490, height, GdkPixbuf.InterpType.BILINEAR)
                    buffer.insert_pixbuf(buffer.get_end_iter(), pixbuf)
                    buffer.insert(buffer.get_end_iter(), '\n')
                else:
                    buffer.insert_with_tags_by_name(buffer.get_end_iter(), value + '\n', style)
        text.scroll_to_iter(buffer.get_start_iter(), 0, True, 0, 0)

    app = Gtk.Window(title='MATE Desktop User Guide', icon_name='help-browser')
    app.set_default_size(900, 610)
    pane = Gtk.Paned(orientation=Gtk.Orientation.HORIZONTAL)
    app.add(pane)
    for child in (tree, text):
        scroll = Gtk.ScrolledWindow()
        scroll.add(child)
        pane.add(scroll)
    pane.set_position(275)
    tree.get_selection().connect('changed', show)
    tree.get_selection().select_iter(topics.get_iter_first())
    return app


if __name__ == '__main__':
    app = window()
    app.connect('destroy', Gtk.main_quit)
    app.show_all()
    Gtk.main()
