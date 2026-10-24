#include "editor/property_list.h"

#include <godot_cpp/classes/editor_interface.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/style_box_empty.hpp>
#include <godot_cpp/classes/text_line.hpp>
#include <godot_cpp/classes/theme.hpp>
#include <godot_cpp/core/math.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include <algorithm>

namespace {

// "(22.6, 0, 9.9)" or "Vector3(22.6, 0, 9.9)" -> its numbers, for x/y/z labels; empty for
// anything else.
PackedStringArray vector_parts(const String &p_value) {
	const int open = p_value.find("(");
	if (open < 0 || !p_value.ends_with(")")) {
		return PackedStringArray();
	}
	const String prefix = p_value.left(open);
	if (!prefix.is_empty() && !prefix.begins_with("Vector")) {
		return PackedStringArray();
	}
	const PackedStringArray parts = p_value.substr(open + 1, p_value.length() - open - 2).split(",");
	if (parts.size() < 2 || parts.size() > 4) {
		return PackedStringArray();
	}
	PackedStringArray numbers;
	for (const String &part : parts) {
		const String number = part.strip_edges();
		if (!number.is_valid_float()) {
			return PackedStringArray();
		}
		numbers.push_back(number);
	}
	return numbers;
}

// A value as the Inspector words it: On / Off for booleans.
String shown(const String &p_value) {
	if (p_value == "true") {
		return "On";
	}
	if (p_value == "false") {
		return "Off";
	}
	return p_value;
}

// A part of a shown value that can change on its own: a number of a vector or color, an entry of a
// list ("W, Ctrl+S"); where it is in the value. Anything else is one part.
struct Part {
	String text;
	int from = 0;
	int to = 0;
};

// The same split as vector_parts, so a vector's parts are its numbers.
std::vector<Part> value_parts(const String &p_value) {
	int start = 0;
	int end = p_value.length();
	const int open = p_value.find("(");
	if (open >= 0 && p_value.ends_with(")")) {
		start = open + 1;
		end = p_value.length() - 1;
	}
	std::vector<Part> parts;
	int from = start;
	while (from <= end) {
		int comma = p_value.find(",", from);
		if (comma < 0 || comma > end) {
			comma = end;
		}
		int a = from;
		int b = comma;
		while (a < b && p_value[a] == ' ') {
			a++;
		}
		while (b > a && p_value[b - 1] == ' ') {
			b--;
		}
		parts.push_back({ p_value.substr(a, b - a), a, b });
		from = comma + 1;
	}
	return parts;
}

// Which parts of each side changed, to dim the others: by position when both have as many, else the
// ones the other side doesn't have (an input action's added key).
void changed_parts(const String &p_old, const String &p_new, std::vector<bool> &r_old, std::vector<bool> &r_new) {
	const std::vector<Part> old_parts = value_parts(shown(p_old));
	const std::vector<Part> new_parts = value_parts(shown(p_new));
	auto missing = [](const Part &p_part, const std::vector<Part> &p_other) {
		for (const Part &other : p_other) {
			if (other.text == p_part.text) {
				return false;
			}
		}
		return true;
	};
	const bool same_shape = old_parts.size() == new_parts.size();
	r_old.resize(old_parts.size());
	r_new.resize(new_parts.size());
	for (size_t i = 0; i < old_parts.size(); i++) {
		r_old[i] = same_shape ? old_parts[i].text != new_parts[i].text : missing(old_parts[i], new_parts);
	}
	for (size_t i = 0; i < new_parts.size(); i++) {
		r_new[i] = same_shape ? r_old[i] : missing(new_parts[i], old_parts);
	}
}

// Where a property row's parts go, in a row p_width wide from p_x.
struct Columns {
	float name_x = 0;
	float value_x = 0; // Where the values start...
	float end = 0; // ... and end.
};

Columns columns(float p_x, float p_width, float p_name_width, float p_scale) {
	Columns c;
	c.name_x = p_x + 16 * p_scale;
	c.value_x = c.name_x + MIN(p_name_width, p_width * 0.45f) + 12 * p_scale;
	c.end = p_x + p_width - 4 * p_scale;
	return c;
}

// Between an old value and the new one, side by side.
String arrow() {
	return String::utf8("→");
}

float arrow_width(const Ref<Font> &p_font, int p_size, float p_scale) {
	return p_font->get_string_size(arrow(), HORIZONTAL_ALIGNMENT_LEFT, -1, p_size).x + 20 * p_scale;
}

// "new" or "removed" after a property only one side has.
int tag_size(int p_size) {
	return Math::round(p_size * 0.85f);
}

float tag_width(const Ref<Font> &p_font, const String &p_tag, int p_size, float p_scale) {
	return p_font->get_string_size(p_tag, HORIZONTAL_ALIGNMENT_LEFT, -1, tag_size(p_size)).x + 10 * p_scale;
}

} // namespace

GitPropertyList::GitPropertyList() {
	set_columns(1);
	set_hide_root(true);
	set_hide_folding(true);
	set_focus_mode(FOCUS_NONE);
	set_select_mode(SELECT_ROW);
	create_item();
	// Read-only: no hover or selection boxes (gotcha 47). Set here, not on THEME_CHANGED: an
	// override sends THEME_CHANGED again, which recursed until the stack ran out.
	Ref<StyleBoxEmpty> empty;
	empty.instantiate();
	for (const char *name : { "panel", "focus", "hovered", "hovered_dimmed", "hovered_selected", "hovered_selected_focus", "selected", "selected_focus", "cursor", "cursor_unfocused" }) {
		add_theme_stylebox_override(name, empty);
	}
}

void GitPropertyList::_notification(int p_what) {
	if ((p_what == NOTIFICATION_THEME_CHANGED || p_what == NOTIFICATION_READY) && is_inside_tree()) {
		_update_theme_cache();
		_queue_layout();
	} else if (p_what == NOTIFICATION_RESIZED) {
		_queue_layout();
	}
}

void GitPropertyList::_queue_layout() {
	if (!layout_queued) {
		layout_queued = true;
		callable_mp(this, &GitPropertyList::_update_layout).call_deferred();
	}
}

// Which rows fit "old → new" on one line, and so how tall each is. Decided from the list's own
// width less a scroll bar's, whether one shows or not, never from what the rows need: a scroll
// bar coming and going with the heights can't flip the decision back and forth (gotcha 43).
void GitPropertyList::_update_layout() {
	layout_queued = false;
	if (theme_cache.font.is_null() || get_root() == nullptr) {
		return;
	}
	const float scale = theme_cache.scale;
	const Columns c = columns(0, get_size().x - 16 * scale, name_width, scale);
	const Ref<Font> &font = theme_cache.font;
	const float room = c.end - c.value_x - arrow_width(font, theme_cache.font_size, scale); // For both values.
	for (TreeItem *item = get_root()->get_first_child(); item; item = item->get_next()) {
		const Dictionary data = item->get_metadata(0);
		if (String(data.get("kind", String())) != "property" || !bool(data.get("has_old", false)) || !bool(data.get("has_new", false))) {
			continue;
		}
		// Each row's arrow right after its old value, not lined up from row to row: lined up, a
		// short value ("1.0") sat a long way from its new one (maintainer, 2026-10-24: next to each
		// other). The new value goes under the old one when both don't fit.
		const float width = _draw_value(data.get("old", String()), 0, 0, 1e6, std::vector<bool>(), false) + _draw_value(data.get("new", String()), 0, 0, 1e6, std::vector<bool>(), false);
		const bool stacked = width > room;
		item->set_meta("git_stacked", stacked);
		item->set_custom_minimum_height(Math::round(theme_cache.line * (stacked ? 2 : 1) + 6 * scale));
	}
	queue_redraw();
}

void GitPropertyList::_update_theme_cache() {
	const Ref<Theme> editor = EditorInterface::get_singleton()->get_editor_theme();
	theme_cache.scale = EditorInterface::get_singleton()->get_editor_scale();
	theme_cache.font = get_theme_font("font");
	theme_cache.bold = editor->has_font("bold", "EditorFonts") ? editor->get_font("bold", "EditorFonts") : theme_cache.font;
	theme_cache.font_size = get_theme_font_size("font_size");
	theme_cache.text = get_theme_color("font_color");
	theme_cache.name = theme_cache.text * Color(1, 1, 1, 0.8);
	theme_cache.dim = theme_cache.text * Color(1, 1, 1, 0.5);
	const char *axes[4] = { "property_color_x", "property_color_y", "property_color_z", "property_color_w" };
	for (int i = 0; i < 4; i++) {
		theme_cache.axis[i] = editor->has_color(axes[i], "Editor") ? editor->get_color(axes[i], "Editor") : theme_cache.text;
	}
	theme_cache.section = editor->has_stylebox("bg", "EditorInspectorCategory") ? editor->get_stylebox("bg", "EditorInspectorCategory") : Ref<StyleBox>();
	theme_cache.line = theme_cache.font.is_valid() ? theme_cache.font->get_height(theme_cache.font_size) : 16;
	queue_redraw();
}

void GitPropertyList::clear_list() {
	clear();
	create_item();
	name_width = 0;
}

TreeItem *GitPropertyList::_add_row(const String &p_kind, const Dictionary &p_data, int p_lines) {
	if (theme_cache.font.is_null()) {
		_update_theme_cache();
	}
	TreeItem *item = create_item(get_root());
	Dictionary data = p_data;
	data["kind"] = p_kind;
	item->set_metadata(0, data);
	item->set_cell_mode(0, TreeItem::CELL_MODE_CUSTOM);
	item->set_custom_draw_callback(0, callable_mp(this, &GitPropertyList::_draw_row));
	item->set_selectable(0, false);
	item->set_custom_minimum_height(Math::round(theme_cache.line * p_lines + (p_kind == "title" ? 12 : 6) * theme_cache.scale));
	return item;
}

void GitPropertyList::add_title(const Ref<Texture2D> &p_icon, const String &p_name, const String &p_detail, const String &p_status, const Color &p_status_color) {
	Dictionary data;
	data["icon"] = p_icon;
	data["name"] = p_name;
	data["detail"] = p_detail;
	data["status"] = p_status;
	data["status_color"] = p_status_color;
	_add_row("title", data, 1);
}

void GitPropertyList::add_section(const String &p_title) {
	Dictionary data;
	data["name"] = p_title;
	_add_row("section", data, 1);
}

void GitPropertyList::add_property(const String &p_name, const String &p_old, bool p_has_old, const String &p_new, bool p_has_new, const String &p_tooltip) {
	Dictionary data;
	data["name"] = p_name;
	data["old"] = p_old;
	data["new"] = p_new;
	data["has_old"] = p_has_old;
	data["has_new"] = p_has_new;
	TreeItem *item = _add_row("property", data, p_has_old && p_has_new ? 2 : 1);
	item->set_tooltip_text(0, p_tooltip.is_empty() ? vformat("%s\n%s", p_name, p_has_new ? p_new : p_old) : p_tooltip);
	if (theme_cache.font.is_valid()) {
		name_width = MAX(name_width, theme_cache.font->get_string_size(p_name, HORIZONTAL_ALIGNMENT_LEFT, -1, theme_cache.font_size).x);
	}
	_queue_layout();
}

void GitPropertyList::add_note(const String &p_text, const String &p_tooltip) {
	Dictionary data;
	data["name"] = p_text;
	TreeItem *item = _add_row("note", data, 1);
	item->set_tooltip_text(0, p_tooltip);
}

// Draws p_value from p_x on p_baseline, trimmed at p_right; a vector as "x 1  y 2  z 3" in the
// axis colors, a color with a swatch first. When p_changed flags only some parts (see
// value_parts), the others are dimmed, so what changed stands out without a color of its own.
// Returns where it ends; with p_draw false, only that.
float GitPropertyList::_draw_value(const String &p_value, float p_x, float p_baseline, float p_right, const std::vector<bool> &p_changed, bool p_draw) {
	const RID canvas = get_custom_drawing_canvas_item();
	const Ref<Font> &font = theme_cache.font;
	const int size = theme_cache.font_size;
	auto part_color = [&](size_t p_part) {
		return p_part < p_changed.size() && !p_changed[p_part] ? theme_cache.dim : theme_cache.text;
	};
	float x = p_x;
	const PackedStringArray numbers = vector_parts(p_value);
	if (!numbers.is_empty()) {
		static const char *labels[4] = { "x", "y", "z", "w" };
		for (int i = 0; i < numbers.size() && x < p_right; i++) {
			if (p_draw) {
				font->draw_string(canvas, Vector2(x, p_baseline), labels[i], HORIZONTAL_ALIGNMENT_LEFT, -1, size, theme_cache.axis[i]);
			}
			x += font->get_string_size(labels[i], HORIZONTAL_ALIGNMENT_LEFT, -1, size).x + 4 * theme_cache.scale;
			if (p_draw) {
				font->draw_string(canvas, Vector2(x, p_baseline), numbers[i], HORIZONTAL_ALIGNMENT_LEFT, MAX(0.0f, p_right - x), size, part_color(i));
			}
			x += font->get_string_size(numbers[i], HORIZONTAL_ALIGNMENT_LEFT, -1, size).x;
			if (i + 1 < numbers.size()) {
				x += 14 * theme_cache.scale;
			}
		}
		return x;
	}
	if (p_value.begins_with("Color(")) {
		const Variant color = UtilityFunctions::str_to_var(p_value);
		if (color.get_type() == Variant::COLOR) {
			const float side = theme_cache.line * 0.7f;
			if (p_draw) {
				RenderingServer::get_singleton()->canvas_item_add_rect(canvas, Rect2(x, p_baseline - side * 0.85f, side * 1.6f, side), (Color)color);
			}
			x += side * 1.6f + 6 * theme_cache.scale;
		}
	}
	const String text = shown(p_value);
	if (std::find(p_changed.begin(), p_changed.end(), false) != p_changed.end()) {
		// Run by run, the parts that stayed dimmed (cut off at p_right, without an ellipsis).
		const std::vector<Part> parts = value_parts(text);
		auto run = [&](int p_from, int p_to, const Color &p_color) {
			if (p_to <= p_from || x >= p_right) {
				return;
			}
			const String piece = text.substr(p_from, p_to - p_from);
			if (p_draw) {
				font->draw_string(canvas, Vector2(x, p_baseline), piece, HORIZONTAL_ALIGNMENT_LEFT, MAX(0.0f, p_right - x), size, p_color);
			}
			x += font->get_string_size(piece, HORIZONTAL_ALIGNMENT_LEFT, -1, size).x;
		};
		int from = 0;
		for (size_t i = 0; i < parts.size(); i++) {
			run(from, parts[i].from, theme_cache.text);
			run(parts[i].from, parts[i].to, part_color(i));
			from = parts[i].to;
		}
		run(from, text.length(), theme_cache.text);
		return MIN(x, p_right);
	}
	Ref<TextLine> line;
	line.instantiate();
	line->add_string(text, font, size);
	line->set_width(MAX(0.0f, p_right - x));
	line->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	if (p_draw) {
		line->draw(canvas, Vector2(x, p_baseline - font->get_ascent(size)), theme_cache.text);
	}
	return x + MIN(line->get_size().x, MAX(0.0f, p_right - x));
}

void GitPropertyList::_draw_row(TreeItem *p_item, const Rect2 &p_rect) {
	const Dictionary data = p_item->get_metadata(0);
	const String kind = data.get("kind", String());
	const RID canvas = get_custom_drawing_canvas_item();
	const Ref<Font> &font = theme_cache.font;
	const int size = theme_cache.font_size;
	const float scale = theme_cache.scale;
	const float pad = 8 * scale;
	const float right = p_rect.get_end().x - pad;
	const float first_baseline = p_rect.position.y + 3 * scale + (theme_cache.line - font->get_height(size)) / 2 + font->get_ascent(size);

	if (kind == "section") {
		const Rect2 band(p_rect.position.x, p_rect.position.y + 1 * scale, p_rect.size.x, p_rect.size.y - 2 * scale);
		if (theme_cache.section.is_valid()) {
			theme_cache.section->draw(canvas, band);
		}
		const String title = data.get("name", String());
		const float width = theme_cache.bold->get_string_size(title, HORIZONTAL_ALIGNMENT_LEFT, -1, size).x;
		const float baseline = band.position.y + (band.size.y - theme_cache.bold->get_height(size)) / 2 + theme_cache.bold->get_ascent(size);
		theme_cache.bold->draw_string(canvas, Vector2(band.position.x + (band.size.x - width) / 2, baseline), title, HORIZONTAL_ALIGNMENT_LEFT, -1, size, theme_cache.text);
		return;
	}
	if (kind == "title") {
		float x = p_rect.position.x + pad;
		const float middle = p_rect.position.y + p_rect.size.y / 2;
		const float baseline = middle - font->get_height(size) / 2 + font->get_ascent(size);
		const Ref<Texture2D> icon = data.get("icon", Variant());
		if (icon.is_valid()) {
			icon->draw(canvas, Vector2(x, middle - icon->get_height() / 2.0f));
			x += icon->get_width() + 6 * scale;
		}
		const String name = data.get("name", String());
		theme_cache.bold->draw_string(canvas, Vector2(x, baseline), name, HORIZONTAL_ALIGNMENT_LEFT, MAX(0.0f, right - x), size, theme_cache.text);
		x += theme_cache.bold->get_string_size(name, HORIZONTAL_ALIGNMENT_LEFT, -1, size).x + 10 * scale;
		const String detail = data.get("detail", String());
		if (!detail.is_empty() && x < right) {
			font->draw_string(canvas, Vector2(x, baseline), detail, HORIZONTAL_ALIGNMENT_LEFT, MAX(0.0f, right - x), size, theme_cache.dim);
			x += font->get_string_size(detail, HORIZONTAL_ALIGNMENT_LEFT, -1, size).x + 10 * scale;
		}
		const String status = data.get("status", String());
		if (!status.is_empty() && x < right) {
			const Color color = data.get("status_color", theme_cache.text);
			const int pill_size = Math::round(size * 0.85f);
			const float width = font->get_string_size(status, HORIZONTAL_ALIGNMENT_LEFT, -1, pill_size).x + 14 * scale;
			const float height = font->get_height(pill_size) + 2 * scale;
			const Rect2 pill(x, middle - height / 2, width, height);
			RenderingServer::get_singleton()->canvas_item_add_rect(canvas, pill, color * Color(1, 1, 1, 0.18f));
			font->draw_string(canvas, Vector2(x + 7 * scale, middle - font->get_height(pill_size) / 2 + font->get_ascent(pill_size)), status, HORIZONTAL_ALIGNMENT_LEFT, -1, pill_size, color);
		}
		return;
	}
	if (kind == "note") {
		font->draw_string(canvas, Vector2(p_rect.position.x + pad, first_baseline), data.get("name", String()), HORIZONTAL_ALIGNMENT_LEFT, MAX(0.0f, right - p_rect.position.x - pad), size, theme_cache.dim);
		return;
	}

	// A property: its name, then "old → new", or its value and "new" / "removed" when only one side
	// has it. Old and new in the same format and the same color, the parts that stayed dimmed: an
	// old value worded differently ("was 32, 32" under "x 40  y 32") made the two hard to compare,
	// an arrow pointing from a value to nothing made no sense, and red and green (tinted bands,
	// then text) were too much color next to the axis labels, with the arrow already saying which
	// is which (maintainer, 2026-10-24).
	const Columns c = columns(p_rect.position.x, p_rect.size.x, name_width, scale);
	const String name = data.get("name", String());
	font->draw_string(canvas, Vector2(c.name_x, first_baseline), name, HORIZONTAL_ALIGNMENT_LEFT, MAX(0.0f, c.value_x - c.name_x - 6 * scale), size, theme_cache.name);
	const bool has_old = data.get("has_old", false);
	const bool has_new = data.get("has_new", false);
	if (!has_old || !has_new) {
		const float end = _draw_value(data.get(has_old ? "old" : "new", String()), c.value_x, first_baseline, c.end, std::vector<bool>());
		font->draw_string(canvas, Vector2(end + 10 * scale, first_baseline), has_new ? "new" : "removed", HORIZONTAL_ALIGNMENT_LEFT, -1, tag_size(size), theme_cache.dim);
		return;
	}
	std::vector<bool> old_changed;
	std::vector<bool> new_changed;
	changed_parts(data.get("old", String()), data.get("new", String()), old_changed, new_changed);
	const float old_end = _draw_value(data.get("old", String()), c.value_x, first_baseline, c.end, old_changed);
	const bool stacked = p_item->get_meta("git_stacked", true);
	// One over the other, the new value's line starts with the arrow.
	const float arrow_x = stacked ? c.value_x : old_end + 10 * scale;
	const float baseline = stacked ? first_baseline + theme_cache.line : first_baseline;
	font->draw_string(canvas, Vector2(arrow_x, baseline), arrow(), HORIZONTAL_ALIGNMENT_LEFT, -1, size, theme_cache.dim);
	const float new_x = arrow_x + font->get_string_size(arrow(), HORIZONTAL_ALIGNMENT_LEFT, -1, size).x + 10 * scale;
	_draw_value(data.get("new", String()), new_x, baseline, c.end, new_changed);
}
