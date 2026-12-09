# -*- coding: utf-8 -*-
#
# RTI Routing Service Lattice Adapter documentation build configuration file.

project = 'RTI Routing Service Lattice Adapter'
copyright = '2026, Real-Time Innovations, Inc.'
author = 'Real-Time Innovations, Inc.'

release = '1.0.0'
version = release

extensions = []
source_suffix = '.rst'
master_doc = 'index'
language = 'en'
exclude_patterns = ['_build', 'Thumbs.db', '.DS_Store']
pygments_style = 'sphinx'
todo_include_todos = False

numfig = True
numfig_format = {
    'figure': 'Figure %s',
    'table': 'Table %s',
    'code-block': 'Listing %s',
    'section': 'Section %s',
}

try:
    import sphinx_rtd_theme  # noqa: F401
    html_theme = 'sphinx_rtd_theme'
except ImportError:
    html_theme = 'alabaster'

htmlhelp_basename = 'RTIConnextGatewayLatticeDoc'
