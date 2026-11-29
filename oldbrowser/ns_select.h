#pragma once
#include <libcss/libcss.h>
#include <dom/dom.h>

int ns_css_select_init(void);

extern css_select_handler ns_select_handler;

extern css_unit_ctx ns_css_unit_ctx;

css_select_results *ns_css_select_style(css_select_ctx *select, dom_node *node,
		const css_computed_style *parent);
