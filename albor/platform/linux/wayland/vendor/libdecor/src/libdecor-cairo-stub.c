#include "config.h"

#include "libdecor-plugin.h"

/* the fallback build has no cairo plugin, so the loader's constructor reports none and the built-in fallback runs (§5.3) */
static struct libdecor_plugin*
no_cairo_plugin(struct libdecor* context)
{
	(void) context;
	return NULL;
}

/* the loader references the cairo description directly, which a fallback build resolves to this stub (§5.3) */
const struct libdecor_plugin_description albor_libdecor_cairo_plugin_description = {
	.api_version = LIBDECOR_PLUGIN_API_VERSION,
	.description = "unavailable",
	.capabilities = 0,
	.priorities = NULL,
	.constructor = no_cairo_plugin,
	.conflicting_symbols = {NULL},
};
