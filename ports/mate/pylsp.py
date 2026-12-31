"""Install the Python LSP entry point alongside MATE's Python runtime."""


def stage(src, root, elf, copy, tree, link):
    # The Python tree staged for Mozo includes the pinned packages, their
    # entry point metadata and Jedi's typeshed. Keep them together so pluggy
    # can discover completion, navigation and Pyflakes diagnostics at startup.
    site = root / 'usr/lib/python3.12/site-packages'
    for module in ('pylsp', 'pylsp_jsonrpc', 'jedi', 'parso', 'pluggy', 'pyflakes'):
        if not (site / module / '__init__.py').is_file():
            raise FileNotFoundError(f'pylsp needs {module} in {site}')
    script = copy('usr/bin/pylsp')
    # The system Python tree is read-only. Keep the original console entry
    # point and use the guest's Python launcher without writing .pyc files.
    script.write_text('#!/usr/bin/python3 -B\n' + script.read_text().split('\n', 1)[1])
