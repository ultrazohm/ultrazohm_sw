from urllib.parse import quote

from docutils import nodes
from sphinx import addnodes
from sphinx.roles import XRefRole
from sphinx.util.osutil import relative_uri


class PdfRole(XRefRole):
	nodeclass = addnodes.download_reference

	def process_link(self, env, refnode, has_explicit_title, title, target):
		filename, sep, page = target.partition("#page=")

		if sep:
			refnode["uz_pdfpage"] = page

		return title, filename


def resolve_pdf_links(app, doctree, docname):
	if not getattr(app.builder, "download_support", False):
		return

	for node in doctree.traverse(addnodes.download_reference):
		if "uz_pdfpage" not in node or "filename" not in node:
			continue

		uri = relative_uri(
			app.builder.get_target_uri(docname),
			"_downloads/" + quote(node["filename"]),
		)
		uri += "#page=" + node["uz_pdfpage"]

		node.replace_self(nodes.reference(
			"", "", *node.children,
			refuri=uri,
			internal=True,
		))


def setup(app):
	app.add_role("uz_pdfpg", PdfRole())
	app.connect("doctree-resolved", resolve_pdf_links)

	return {
		"version": "0.1",
		"parallel_read_safe": True,
		"parallel_write_safe": True,
	}
