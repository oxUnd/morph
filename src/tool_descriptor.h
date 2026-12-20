#ifndef MORPH_TOOL_DESCRIPTOR_H
#define MORPH_TOOL_DESCRIPTOR_H

#define TOOL_EMPTY_INPUT_SCHEMA                                                                    \
	"{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}"
#define TOOL_OBJECT_OUTPUT_SCHEMA "{\"type\":\"object\",\"properties\":{}}"

enum tool_input_kind {
	TOOL_INPUT_JSON = 0,
	TOOL_INPUT_TEXT,
};

/* Descriptor strings are borrowed views unless created by tool_desc_clone(). */
struct tool_desc {
	const char *name;
	const char *title;
	const char *description;
	const char *input_schema;
	const char *output_schema;
	enum tool_input_kind input_kind;
	const char *input_format;
};

#endif
