# Configuration file for the Sphinx documentation builder.
#
# For the full list of built-in configuration values, see the documentation:
# https://www.sphinx-doc.org/en/master/usage/configuration.html

import os
import pathlib
import sys

# ultrazohm_dataviewer library API (ultrazohm_dataviewer.api does not import the GUI stack)
sys.path.insert(0, str(pathlib.Path(__file__).parents[2] / "ultrazohm_dataviewer" / "src"))
# Other extensions (not appending as per https://www.sphinx-doc.org/en/master/usage/extensions/index.html#where-to-put-your-own-extensions, but following TS's lead)
sys.path.insert(0, str(pathlib.Path(__file__).parents[1] / '_extensions'))

# -- Project information -----------------------------------------------------
# https://www.sphinx-doc.org/en/master/usage/configuration.html#project-information

project = 'UltraZohm'
copyright = '2026, UltraZohm Community'
author = 'UltraZohm Community'

# -- General configuration ---------------------------------------------------
# https://www.sphinx-doc.org/en/master/usage/configuration.html#general-configuration

extensions = [
    "sphinxcontrib.mermaid",
    "sphinxcontrib.youtube",
    "sphinx_issues",
    "sphinx_copybutton",
    "sphinxcontrib.tikz",
    "sphinx.ext.mathjax",
    "sphinx.ext.autodoc",
    "sphinx.ext.napoleon",
    "breathe",
    "sphinx_plotly_directive", # https://matplotlib.org/stable/api/sphinxext_plot_directive_api.html#module-matplotlib.sphinxext.plot_directive
    "bokeh.sphinxext.bokeh_plot",
    "matplotlib.sphinxext.plot_directive",
    "sphinx_design",
    "sphinx_sitemap",
    "uz_pdfpage",
]

autodoc_default_options = {
    "members": True,
    "show-inheritance": True,
}
autodoc_member_order = "bysource"

plotly_pre_code = """
import plotly.io as pio
pio.templates.default = \"plotly_white\"
"""

templates_path = ['_templates']
exclude_patterns = []
# Purple UZ symbol (copy of ultrazohm-extension/media/ultrazohm.svg), used as favicon and header logo.
html_favicon = "favicon.svg"
html_logo = "favicon.svg"

tikz_proc_suite = "GhostScript"
breathe_projects = {"doxygen_baremetal_r5": "../doxygen_output/xml"}
breathe_default_project = "doxygen_baremetal_r5"
breathe_domain_by_extension = {
    "h": "c",
}

issues_uri = "https://github.com/ultrazohm/ultrazohm_sw/issues/{issue}"
issues_pr_uri = "https://github.com/ultrazohm/ultrazohm_sw/pull/{pr}"
issues_commit_uri = "https://github.com/ultrazohm/ultrazohm_sw/commit/{commit}"

latex_engine = "lualatex"

# -- Options for HTML output -------------------------------------------------
# https://www.sphinx-doc.org/en/master/usage/configuration.html#options-for-html-output

html_theme = 'pydata_sphinx_theme'
html_theme_options = {
    "navigation_with_keys": True,
    "use_edit_page_button": True,
    # Show the project name next to the header logo.
    "logo": {"text": "UltraZohm"},
    # Loaded from a URL so the theme adds a close button (hidden for 14 days).
    # Text: docs/source/_static/announcement.html
    "announcement": "https://ultrazohm.org/_static/announcement.html",
    "github_url": "https://github.com/ultrazohm/ultrazohm_sw",
    # Version dropdown: main is published at the site root, develop under /dev/.
    # CI sets DOCS_VERSION to "stable" or "dev"; see .github/workflows/github_pages.yml.
    "switcher": {
        "json_url": "https://ultrazohm.org/_static/switcher.json",
        "version_match": os.environ.get("DOCS_VERSION", "dev"),
    },
    # Do not fetch switcher.json during the build, so -W builds work offline.
    "check_switcher": False,
    "navbar_end": ["version-switcher", "theme-switcher", "navbar-icon-links"],
    # Privacy-friendly analytics by Plausible (no cookies), see
    # https://pydata-sphinx-theme.readthedocs.io/en/stable/user_guide/analytics.html
    "analytics": {
        "plausible_analytics_domain": "ultrazohm.org",
        "plausible_analytics_url": "https://plausible.io/js/pa-D3dpNGPEIgNgFWOXYoaGE.js",
    },
}

html_static_path = ['_static']

# Also sets the canonical link of every page: pages under /dev/ point to the main version.
html_baseurl = "https://ultrazohm.org/"
html_extra_path = ["robots.txt"]
sitemap_url_scheme = "{link}"
sitemap_excludes = ["search.html", "genindex.html"]


# The theme only loads the Plausible script. The site-specific pa-*.js script
# additionally needs this init call from the Plausible snippet to start tracking.
def setup(app):
    app.add_js_file(
        None,
        body=(
            "window.plausible=window.plausible||function(){(plausible.q=plausible.q||[]).push(arguments)},"
            "plausible.init=plausible.init||function(i){plausible.o=i||{}};"
            "plausible.init();"
        ),
    )

html_context = {
    "github_user": "ultrazohm",  # Username
    "github_repo": "ultrazohm_sw",  # Repo name
    "github_version": "main",  # Version
    "doc_path": "docs/source",  # Path in the checkout to the docs root
}


# enables numbered figures
numfig = True
# For numbering equations directly with sphinx
# https://stackoverflow.com/questions/50631942/how-does-equation-numbering-work-for-sphinx
math_numfig = True
numfig_secnum_depth = 2
math_eqref_format = "Eq.{number}"

# For Mathjax rendering instead of picture, according to
mathjax_config = {
    "TeX": {"equationNumbers": {"autoNumber": "AMS", "useLabelIds": True}},
}
mathjax_path = (
    "https://cdn.jsdelivr.net/npm/mathjax@2/MathJax.js?config=TeX-AMS-MML_HTMLorMML"
)

# https://github.com/michaeljones/breathe/issues/696
nitpick_ignore = [
    ("c:identifier", "int32_t"),
    ("c:identifier", "uint32_t"),
    ("c:identifier", "int64_t"),
    ("c:identifier", "uint64_t"),
    ("c:identifier", "int16_t"),
    ("c:identifier", "uint16_t"),
    ("c:identifier", "size_t"),
    ("c:identifier", "uintptr_t"),
    ("c:identifier", "bool"),
    ("py:class", "numpy.ndarray"),
    ("py:class", "ultrazohm_dataviewer.analysis.FftResult"),
]

tikz_latex_preamble = r"\newcommand\Foo[1]{Z}" # https://github.com/sphinx-contrib/tikz/issues/19
