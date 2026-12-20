#include "chat-worker.hpp"
#include "style-editor.hpp"

#include <obs-module.h>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QThread>
#include <mutex>

#define T(x) obs_module_text(x)

struct ChatSource {
	obs_source_t *src = nullptr;
	QThread thread;
	ChatWorker *worker = nullptr;
	std::mutex mtx;
	QImage frame;
	bool fresh = false;
	gs_texture_t *tex = nullptr;
	uint32_t cx = 400, cy = 600;
};

// Theme presets: applied on top of the current settings when picked
static const char *PRESETS[][2] = {
	{"Theme.Default", R"({"msg_bg_color":0,"msg_radius":0,"msg_padding":2,"msg_spacing":4,"outline":true,
		"outline_size":2,"shadow":false,"show_badges":true,"emote_scale":1.5})"},
	{"Theme.Bubble", R"({"msg_bg_color":3222804504,"msg_radius":12,"msg_padding":10,"msg_spacing":8,
		"outline":false,"shadow":false,"show_badges":true,"emote_scale":1.5})"},
	{"Theme.Minimal", R"({"msg_bg_color":0,"msg_radius":0,"msg_padding":0,"msg_spacing":6,"outline":false,
		"shadow":true,"show_badges":false,"emote_scale":1.5})"},
	{"Theme.Compact", R"({"msg_bg_color":0,"msg_radius":0,"msg_padding":0,"msg_spacing":0,"outline":true,
		"outline_size":1,"shadow":false,"show_badges":true,"emote_scale":1.0})"},
};

static void update(void *data, obs_data_t *s)
{
	auto *cs = static_cast<ChatSource *>(data);
	const QJsonObject j = settingsJson(s);
	ChatConfig c;
	c.style.read(j);
	c.channel = j["channel"].toString().trimmed().toLower().remove('#');
	c.bttv = j["bttv"].toBool();
	c.ffz = j["ffz"].toBool();
	c.stv = j["seventv"].toBool();
	c.hideCommands = j["hide_commands"].toBool();
	c.alerts = j["show_alerts"].toBool();
	c.replies = j["show_replies"].toBool();
	c.width = j["width"].toInt();
	c.height = j["height"].toInt();
	c.maxMsgs = j["max_messages"].toInt();
	c.fadeSec = j["fade_seconds"].toInt();
	c.test = j["test_mode"].toBool();
	c.testMs = int(j["test_interval"].toDouble() * 1000);
	for (const QString &u : j["ignored_users"].toString().split(',', Qt::SkipEmptyParts))
		c.ignored << u.trimmed();
	c.rules = parseRules(j["rules"].toString());

	cs->cx = c.width;
	cs->cy = c.height;
	QMetaObject::invokeMethod(cs->worker, [w = cs->worker, c] { w->apply(c); }, Qt::QueuedConnection);
}

static void defaults(obs_data_t *s)
{
	for (const StyleProp &p : STYLE_PROPS) {
		if (p.def.isNull())
			continue;
		std::visit(
			[&](auto m) {
				using T = std::decay_t<decltype(std::declval<ChatStyle>().*m)>;
				if constexpr (std::is_same_v<T, QColor>)
					obs_data_set_default_int(s, p.key,
								 (long long)obsColor(jsonColor(p.def)).toDouble());
				else if constexpr (std::is_same_v<T, QFont>) {
					obs_data_t *f =
						obs_data_create_from_json(QJsonDocument(p.def.toObject()).toJson());
					obs_data_set_default_obj(s, p.key, f);
					obs_data_release(f);
				} else if constexpr (std::is_same_v<T, QString>)
					obs_data_set_default_string(s, p.key, p.def.toString().toUtf8());
				else if constexpr (std::is_same_v<T, bool>)
					obs_data_set_default_bool(s, p.key, p.def.toBool());
				else if constexpr (std::is_same_v<T, double>)
					obs_data_set_default_double(s, p.key, p.def.toDouble());
				else
					obs_data_set_default_int(s, p.key, p.def.toInt());
			},
			p.member);
	}
	obs_data_set_default_int(s, "width", 400);
	obs_data_set_default_int(s, "height", 600);
	obs_data_set_default_int(s, "max_messages", 50);
	obs_data_set_default_double(s, "test_interval", 1.5);
	obs_data_set_default_string(s, "ignored_users", "Nightbot, StreamElements, Streamlabs, Moobot");
	obs_data_set_default_string(s, "rules", "[]");
	for (const char *k : {"bttv", "ffz", "seventv", "hide_commands", "show_alerts", "show_replies"})
		obs_data_set_default_bool(s, k, true);
}

// Built-in presets are tweaks on top of the current look; saved themes (files) replace it whole
static bool presetPicked(obs_properties_t *, obs_property_t *, obs_data_t *s)
{
	QString p = obs_data_get_string(s, "preset");
	if (p.isEmpty())
		return false;
	bool builtin = false;
	for (auto &preset : PRESETS)
		if (p == preset[0] && (builtin = true))
			applyTheme(s, preset[1], false);
	if (QFile f(p); !builtin && f.open(QIODevice::ReadOnly))
		applyTheme(s, f.readAll(), true);
	obs_data_set_string(s, "preset", ""); // one-shot, the user can keep tweaking
	return true;
}

static obs_properties_t *properties(void *data)
{
	auto *cs = static_cast<ChatSource *>(data);
	auto addGroup = [](obs_properties_t *parent, const char *name) {
		obs_properties_t *g = obs_properties_create();
		obs_properties_add_group(parent, name, T(name), OBS_GROUP_NORMAL, g);
		return g;
	};
	auto list = [](obs_properties_t *p, const char *name, std::initializer_list<const char *> items) {
		obs_property_t *l =
			obs_properties_add_list(p, name, T(name), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
		int i = 0;
		for (const char *item : items)
			obs_property_list_add_int(l, T(item), i++);
		return l;
	};

	obs_properties_t *p = obs_properties_create();
	obs_properties_add_text(p, "channel", T("Channel"), OBS_TEXT_DEFAULT);
	obs_properties_add_bool(p, "test_mode", T("TestMode"));
	obs_properties_add_float_slider(p, "test_interval", T("TestInterval"), 0.1, 10.0, 0.1);
	obs_property_t *preset =
		obs_properties_add_list(p, "preset", T("Theme"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(preset, T("Theme.Pick"), "");
	for (auto &pr : PRESETS)
		obs_property_list_add_string(preset, T(pr[0]), pr[0]);
	QDir dir(themesDir());
	for (const QFileInfo &f : dir.entryInfoList({"*.json"}, QDir::Files, QDir::Name))
		obs_property_list_add_string(preset, f.completeBaseName().toUtf8(), f.absoluteFilePath().toUtf8());
	obs_property_set_modified_callback(preset, presetPicked);

	obs_properties_t *themes = addGroup(p, "Themes");
	obs_properties_add_button2(
		themes, "edit_rules", T("EditRules"),
		[](obs_properties_t *, obs_property_t *, void *d) {
			auto *cs = static_cast<ChatSource *>(d);
			openStyleEditor(cs->src, [cs] {
				std::lock_guard<std::mutex> lock(cs->mtx);
				return cs->frame;
			});
			return true; // refresh: the editor changes settings shown here
		},
		cs);
	obs_properties_add_button2(
		themes, "save_theme", T("SaveTheme"),
		[](obs_properties_t *, obs_property_t *, void *d) {
			obs_data_t *s = obs_source_get_settings(static_cast<ChatSource *>(d)->src);
			bool saved = saveTheme(s);
			obs_data_release(s);
			return saved;
		},
		cs);
	obs_properties_add_button2(
		themes, "import_theme", T("ImportTheme"),
		[](obs_properties_t *, obs_property_t *, void *) { return importTheme(); }, nullptr);
	obs_properties_add_button2(
		themes, "open_themes", T("OpenThemes"),
		[](obs_properties_t *, obs_property_t *, void *) {
			openThemesFolder();
			return false;
		},
		nullptr);

	obs_properties_t *look = addGroup(p, "Appearance");
	obs_properties_add_int(look, "width", T("Width"), 50, 8192, 1);
	obs_properties_add_int(look, "height", T("Height"), 50, 8192, 1);
	obs_properties_add_font(look, "font", T("Font"));
	obs_properties_add_color_alpha(look, "text_color", T("TextColor"));
	obs_properties_add_bool(look, "user_colors", T("UserColors"));
	obs_properties_add_color_alpha(look, "bg_color", T("BackgroundColor"));
	obs_properties_add_color_alpha(look, "msg_bg_color", T("MessageBackground"));
	obs_properties_add_color_alpha(look, "highlight_color", T("HighlightColor"));
	obs_properties_add_int_slider(look, "msg_radius", T("CornerRadius"), 0, 100, 1);
	obs_properties_add_int_slider(look, "msg_padding", T("MessagePadding"), 0, 100, 1);
	obs_properties_add_int_slider(look, "msg_spacing", T("MessageSpacing"), 0, 100, 1);
	obs_properties_add_bool(look, "outline", T("Outline"));
	obs_properties_add_color_alpha(look, "outline_color", T("OutlineColor"));
	obs_properties_add_int_slider(look, "outline_size", T("OutlineSize"), 1, 10, 1);
	obs_properties_add_bool(look, "shadow", T("Shadow"));
	obs_properties_add_color_alpha(look, "shadow_color", T("ShadowColor"));
	list(look, "direction", {"Direction.Bottom", "Direction.Top"});
	list(look, "align", {"Align.Left", "Align.Center", "Align.Right"});

	obs_properties_t *behavior = addGroup(p, "Behavior");
	obs_properties_add_int(behavior, "max_messages", T("MaxMessages"), 1, 500, 1);
	obs_properties_add_int(behavior, "fade_seconds", T("FadeSeconds"), 0, 3600, 1);
	list(behavior, "animation", {"Animation.None", "Animation.Fade", "Animation.Slide"});
	obs_properties_add_int_slider(behavior, "anim_ms", T("AnimDuration"), 50, 2000, 10);
	obs_properties_add_bool(behavior, "hide_commands", T("HideCommands"));
	obs_properties_add_text(behavior, "ignored_users", T("IgnoredUsers"), OBS_TEXT_DEFAULT);
	obs_properties_add_bool(behavior, "show_alerts", T("ShowAlerts"));
	obs_properties_add_bool(behavior, "show_replies", T("ShowReplies"));

	obs_properties_t *emotes = addGroup(p, "EmotesBadges");
	obs_properties_add_bool(emotes, "show_badges", T("ShowBadges"));
	obs_properties_add_float_slider(emotes, "emote_scale", T("EmoteScale"), 0.25, 6.0, 0.05);
	obs_properties_add_float_slider(emotes, "badge_scale", T("BadgeScale"), 0.5, 3.0, 0.1);
	obs_properties_add_bool(emotes, "bttv", "BetterTTV");
	obs_properties_add_bool(emotes, "ffz", "FrankerFaceZ");
	obs_properties_add_bool(emotes, "seventv", "7TV");
	return p;
}

static void *create(obs_data_t *settings, obs_source_t *source)
{
	auto *cs = new ChatSource;
	cs->src = source;
	cs->worker = new ChatWorker([cs](const QImage &img) {
		std::lock_guard<std::mutex> lock(cs->mtx);
		cs->frame = img;
		cs->fresh = true;
	});
	cs->worker->moveToThread(&cs->thread);
	QObject::connect(&cs->thread, &QThread::finished, cs->worker, &QObject::deleteLater);
	cs->thread.start();
	update(cs, settings);
	return cs;
}

static void destroy(void *data)
{
	auto *cs = static_cast<ChatSource *>(data);
	cs->thread.quit();
	cs->thread.wait();
	obs_enter_graphics();
	gs_texture_destroy(cs->tex);
	obs_leave_graphics();
	delete cs;
}

static void render(void *data, gs_effect_t *)
{
	auto *cs = static_cast<ChatSource *>(data);
	{
		std::lock_guard<std::mutex> lock(cs->mtx);
		if (cs->fresh) {
			const QImage &f = cs->frame;
			if (!cs->tex || gs_texture_get_width(cs->tex) != (uint32_t)f.width() ||
			    gs_texture_get_height(cs->tex) != (uint32_t)f.height()) {
				gs_texture_destroy(cs->tex);
				cs->tex = gs_texture_create(f.width(), f.height(), GS_BGRA, 1, nullptr, GS_DYNAMIC);
			}
			gs_texture_set_image(cs->tex, f.constBits(), (uint32_t)f.bytesPerLine(), false);
			cs->fresh = false;
		}
	}
	if (!cs->tex)
		return;
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA); // frames are premultiplied
	obs_source_draw(cs->tex, 0, 0, 0, 0, false);
	gs_blend_state_pop();
}

extern "C" void register_chat_source(void)
{
	static obs_source_info info = {};
	info.id = "chatsource_chat";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO;
	info.icon_type = OBS_ICON_TYPE_TEXT;
	info.get_name = [](void *) {
		return T("Chat");
	};
	info.create = create;
	info.destroy = destroy;
	info.update = update;
	info.get_defaults = defaults;
	info.get_properties = properties;
	info.video_render = render;
	info.get_width = [](void *d) {
		return static_cast<ChatSource *>(d)->cx;
	};
	info.get_height = [](void *d) {
		return static_cast<ChatSource *>(d)->cy;
	};
	obs_register_source(&info);
}
