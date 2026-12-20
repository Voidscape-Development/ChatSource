#include "style-editor.hpp"
#include "chat-worker.hpp"

#include <obs-module.h>
#include <algorithm>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QMap>
#include <QTabWidget>
#include <QScrollArea>
#include <QGroupBox>
#include <QFontDialog>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QUrl>

#define T(x) QString::fromUtf8(obs_module_text(x))

// Settings that belong to the source, not to its look: never saved into or applied from a theme
static const char *SKIP[] = {"channel", "test_mode", "test_interval", "preset", "ignored_users", "width", "height"};
static const char *MATCHES[][2] = {{"Match.Everyone", ""},
				   {"Match.Badge", "moderator, vip, subscriber"},
				   {"Match.User", "username, another_user"},
				   {"Match.Keyword", "word, another word"},
				   {"Match.Type", "highlight, alert, action, reply, first"},
				   {"Match.Regex", "https?://\\S+"}};
static const char *TEMPLATES[][2] = {
	{"Template.Blank", R"({"match":0})"},
	{"Template.Broadcaster",
	 R"({"match":1,"value":"broadcaster","style":{"name_pill":"#ffe91916","name_color":"#ffffffff"}})"},
	{"Template.Mods", R"({"match":1,"value":"moderator","style":{"accent_color":"#ff00ad03","accent_width":4}})"},
	{"Template.VIPs", R"({"match":1,"value":"vip","style":{"accent_color":"#ffe005b9","accent_width":4}})"},
	{"Template.Subs", R"({"match":1,"value":"subscriber, founder","style":{"name_upper":true}})"},
	{"Template.First",
	 R"({"match":4,"value":"first","style":{"msg_border_width":2,"msg_border_color":"#ff00a0ff"}})"},
	{"Template.Links", R"({"match":5,"value":"https?://\\S+","hide":true})"},
};

QJsonObject settingsJson(obs_data_t *s)
{
	QJsonObject o;
	for (obs_data_item_t *it = obs_data_first(s); it; obs_data_item_next(&it)) {
		const char *k = obs_data_item_get_name(it);
		switch (obs_data_item_gettype(it)) {
		case OBS_DATA_STRING:
			o[k] = obs_data_item_get_string(it);
			break;
		case OBS_DATA_BOOLEAN:
			o[k] = obs_data_item_get_bool(it);
			break;
		case OBS_DATA_NUMBER:
			o[k] = obs_data_item_numtype(it) == OBS_DATA_NUM_INT ? (double)obs_data_item_get_int(it)
									     : obs_data_item_get_double(it);
			break;
		case OBS_DATA_OBJECT: {
			obs_data_t *d = obs_data_item_get_obj(it);
			o[k] = QJsonDocument::fromJson(obs_data_get_json(d)).object();
			obs_data_release(d);
			break;
		}
		default:
			break;
		}
	}
	return o;
}

QString themesDir()
{
	char *p = obs_module_config_path("themes");
	QString d = QString::fromUtf8(p);
	bfree(p);
	QDir().mkpath(d);
	return d;
}

void applyTheme(obs_data_t *s, const QByteArray &json, bool reset)
{
	obs_data_t *d = obs_data_create_from_json(json.constData());
	if (!d)
		return;
	for (const char *k : SKIP)
		obs_data_erase(d, k);
	if (reset) { // full themes replace the whole look, so drop anything they don't set back to defaults
		QStringList keys;
		for (obs_data_item_t *it = obs_data_first(s); it; obs_data_item_next(&it))
			keys << obs_data_item_get_name(it);
		for (const QString &k : keys)
			if (std::none_of(std::begin(SKIP), std::end(SKIP), [&](const char *x) { return k == x; }))
				obs_data_unset_user_value(s, k.toUtf8());
	}
	obs_data_apply(s, d);
	obs_data_release(d);
}

bool saveTheme(obs_data_t *s)
{
	QString name = QInputDialog::getText(QApplication::activeWindow(), T("SaveTheme"), T("ThemeName"))
			       .remove(QRegularExpression(R"([\\/:*?"<>|])"))
			       .trimmed();
	if (name.isEmpty())
		return false;
	obs_data_t *t = obs_data_create_from_json(obs_data_get_json(s));
	for (const char *k : SKIP)
		obs_data_erase(t, k);
	obs_data_save_json_pretty_safe(t, QDir(themesDir()).filePath(name + ".json").toUtf8(), "tmp", "bak");
	obs_data_release(t);
	return true;
}

bool importTheme()
{
	QString f = QFileDialog::getOpenFileName(QApplication::activeWindow(), T("ImportTheme"), {}, "JSON (*.json)");
	if (f.isEmpty())
		return false;
	QString dst = QDir(themesDir()).filePath(QFileInfo(f).fileName());
	QFile::remove(dst);
	return QFile::copy(f, dst);
}

void openThemesFolder()
{
	QDesktopServices::openUrl(QUrl::fromLocalFile(themesDir()));
}

/* ------------------------------------------------------------ editor ---- */

// One editable style property: an override/"set" checkbox plus a typed value widget
struct Field {
	const StyleProp *p;
	QCheckBox *on;
	QWidget *w;
	std::function<void(const QJsonValue &)> set;
	std::function<QJsonValue()> get;
};

static void paintColor(QPushButton *b, const QColor &c)
{
	b->setText(c.name(QColor::HexArgb));
	b->setStyleSheet(QString("background-color: rgba(%1,%2,%3,%4); color: %5")
				 .arg(c.red())
				 .arg(c.green())
				 .arg(c.blue())
				 .arg(c.alpha())
				 .arg(c.lightness() > 128 || c.alpha() < 100 ? "black" : "white"));
}

static Field makeField(const StyleProp &p, QDialog *dlg, std::function<void()> changed)
{
	Field f{&p, new QCheckBox, nullptr, {}, {}};
	std::visit(
		[&](auto m) {
			using T = std::decay_t<decltype(std::declval<ChatStyle>().*m)>;
			if constexpr (std::is_same_v<T, QColor>) {
				auto *b = new QPushButton;
				f.w = b;
				f.set = [b](const QJsonValue &v) {
					QColor c = v.isNull() ? QColor(Qt::white) : jsonColor(v);
					b->setProperty("c", c);
					paintColor(b, c);
				};
				f.get = [b] {
					return obsColor(b->property("c").value<QColor>());
				};
				QObject::connect(b, &QPushButton::clicked, [b, dlg, changed] {
					QColor c = QColorDialog::getColor(b->property("c").value<QColor>(), dlg, {},
									  QColorDialog::ShowAlphaChannel);
					if (c.isValid()) {
						b->setProperty("c", c);
						paintColor(b, c);
						changed();
					}
				});
			} else if constexpr (std::is_same_v<T, QFont>) {
				auto *b = new QPushButton;
				f.w = b;
				f.set = [b](const QJsonValue &v) {
					QFont fn = jsonFont(v);
					b->setProperty("f", fn);
					b->setText(QString("%1 %2px%3")
							   .arg(fn.family())
							   .arg(fn.pixelSize())
							   .arg(fn.bold() ? " Bold" : ""));
				};
				f.get = [b] {
					QFont fn = b->property("f").value<QFont>();
					return QJsonObject{{"face", fn.family()},
							   {"size", fn.pixelSize()},
							   {"flags", (fn.bold() ? 1 : 0) | (fn.italic() ? 2 : 0)}};
				};
				QObject::connect(b, &QPushButton::clicked, [b, f, dlg, changed] {
					QFont cur = b->property("f").value<QFont>();
					cur.setPointSize(cur.pixelSize());
					bool ok = false;
					QFont fn = QFontDialog::getFont(&ok, cur, dlg);
					if (!ok)
						return;
					fn.setPixelSize(fn.pointSize());
					b->setProperty("f", fn);
					f.set(f.get());
					changed();
				});
			} else if constexpr (std::is_same_v<T, QString>) {
				auto *e = new QLineEdit;
				f.w = e;
				f.set = [e](const QJsonValue &v) {
					e->setText(v.toString());
				};
				f.get = [e] {
					return QJsonValue(e->text());
				};
				QObject::connect(e, &QLineEdit::textEdited, changed);
			} else if constexpr (std::is_same_v<T, bool>) {
				auto *c = new QCheckBox;
				f.w = c;
				f.set = [c](const QJsonValue &v) {
					c->setChecked(v.toBool());
				};
				f.get = [c] {
					return QJsonValue(c->isChecked());
				};
				QObject::connect(c, &QCheckBox::toggled, changed);
			} else if constexpr (std::is_same_v<T, double>) {
				auto *d = new QDoubleSpinBox;
				d->setRange(p.min, p.max);
				d->setSingleStep(0.05);
				f.w = d;
				f.set = [d](const QJsonValue &v) {
					d->setValue(v.toDouble());
				};
				f.get = [d] {
					return QJsonValue(d->value());
				};
				QObject::connect(d, &QDoubleSpinBox::valueChanged, changed);
			} else if (p.items) {
				auto *c = new QComboBox;
				for (const QString &i : QString(p.items).split('|'))
					c->addItem(T(i.toUtf8()));
				f.w = c;
				f.set = [c](const QJsonValue &v) {
					c->setCurrentIndex(v.toInt());
				};
				f.get = [c] {
					return QJsonValue(c->currentIndex());
				};
				QObject::connect(c, &QComboBox::currentIndexChanged, changed);
			} else {
				auto *sp = new QSpinBox;
				sp->setRange(int(p.min), int(p.max));
				f.w = sp;
				f.set = [sp](const QJsonValue &v) {
					sp->setValue(v.toInt());
				};
				f.get = [sp] {
					return QJsonValue(sp->value());
				};
				QObject::connect(sp, &QSpinBox::valueChanged, changed);
			}
		},
		p.member);
	return f;
}

void openStyleEditor(obs_source_t *src, std::function<QImage()> grab)
{
	obs_data_t *settings = obs_source_get_settings(src);
	const QByteArray original = obs_data_get_json(settings); // user values only, for Cancel
	QJsonObject base = settingsJson(settings);
	QJsonArray rules = QJsonDocument::fromJson(base["rules"].toString().toUtf8()).array();
	const bool originalTest = base["test_mode"].toBool();
	auto commit = [&](const QJsonObject &set, const QStringList &unset = {}) {
		for (const QString &k : unset)
			obs_data_unset_user_value(settings, k.toUtf8());
		obs_data_t *d = obs_data_create_from_json(QJsonDocument(set).toJson());
		obs_data_apply(settings, d);
		obs_data_release(d);
		obs_source_update(src, nullptr); // live preview in OBS while editing
	};

	QDialog dlg(QApplication::activeWindow());
	dlg.setWindowTitle(T("StyleRules"));
	dlg.resize(1150, 640);
	auto *test = new QCheckBox(T("Preview.Test"));
	test->setChecked(originalTest);
	auto pushRules = [&] {
		commit({{"rules", QString(QJsonDocument(rules).toJson(QJsonDocument::Compact))},
			{"test_mode", test->isChecked()}});
	};
	QObject::connect(test, &QCheckBox::toggled, pushRules);

	// Preview: the source's own latest frame, scaled to fit, refreshed at ~30 fps
	auto *preview = new QLabel;
	preview->setMinimumSize(240, 300);
	preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
	qint64 shownKey = 0;
	QSize shownSize;
	auto *timer = new QTimer(&dlg);
	QObject::connect(timer, &QTimer::timeout, [&] {
		QImage f = grab();
		if (f.isNull() || (f.cacheKey() == shownKey && preview->size() == shownSize))
			return;
		shownKey = f.cacheKey();
		shownSize = preview->size();
		QPixmap pm(shownSize);
		pm.fill(QColor(24, 24, 28));
		QPainter p(&pm);
		QSize sz = f.size().scaled(pm.size(), Qt::KeepAspectRatio);
		p.drawImage(QRect(QPoint(pm.width() - sz.width(), pm.height() - sz.height()) / 2, sz), f);
		p.end();
		preview->setPixmap(pm);
	});
	timer->start(33);

	// Rule match settings (hidden on the Base Style page)
	auto *ruleBox = new QGroupBox(T("Rule.Section"));
	auto *ruleForm = new QFormLayout(ruleBox);
	auto *label = new QLineEdit;
	auto *enabled = new QCheckBox;
	auto *match = new QComboBox;
	auto *value = new QLineEdit;
	auto *hide = new QCheckBox;
	for (auto &m : MATCHES)
		match->addItem(T(m[0]));
	ruleForm->addRow(T("Rule.Label"), label);
	ruleForm->addRow(T("Rule.Enabled"), enabled);
	ruleForm->addRow(T("Rule.Match"), match);
	ruleForm->addRow(T("Rule.Value"), value);
	ruleForm->addRow(T("Rule.Hide"), hide);

	auto *list = new QListWidget;
	auto *tabs = new QTabWidget;
	std::vector<Field> fields;
	fields.reserve(STYLE_PROPS.size());
	QMap<QString, QFormLayout *> groups;
	bool loading = false;
	auto page = [&] {
		return list->currentRow();
	}; // 0 = base style, n = rules[n - 1]
	auto title = [](const QJsonObject &r) {
		QString l = r["label"].toString();
		return (l.isEmpty() ? T(MATCHES[qBound(0, r["match"].toInt(), 5)][0]) + ' ' + r["value"].toString()
				    : l) +
		       (r["enabled"].toBool(true) ? "" : " (" + T("Rule.Off") + ")");
	};
	auto storeField = [&](Field &f) {
		if (loading || page() < 0)
			return;
		const bool on = f.on->isHidden() || f.on->isChecked();
		f.w->setEnabled(on);
		if (page() == 0) {
			if (on)
				base[f.p->key] = f.get();
			else
				base.remove(f.p->key);
			on ? commit({{f.p->key, f.get()}}) : commit({}, {f.p->key});
			return;
		}
		QJsonObject r = rules[page() - 1].toObject(), st = r["style"].toObject();
		if (on)
			st[f.p->key] = f.get();
		else
			st.remove(f.p->key);
		r["style"] = st;
		rules[page() - 1] = r;
		pushRules();
	};
	for (const StyleProp &p : STYLE_PROPS) {
		if (!groups.contains(p.group)) {
			auto *w = new QWidget;
			groups[p.group] = new QFormLayout(w);
			auto *scroll = new QScrollArea;
			scroll->setWidgetResizable(true);
			scroll->setWidget(w);
			tabs->addTab(scroll, T(p.group));
		}
		Field &f = fields.emplace_back(); // stable address: reserved above
		f = makeField(p, &dlg, [&storeField, &f] { storeField(f); });
		QObject::connect(f.on, &QCheckBox::toggled, [&storeField, &f] { storeField(f); });
		auto *row = new QHBoxLayout;
		row->addWidget(f.on);
		row->addWidget(f.w, 1);
		groups[p.group]->addRow(T(p.label), row);
	}

	auto load = [&] {
		const int pg = page();
		if (pg < 0)
			return;
		loading = true;
		const bool isBase = pg == 0;
		ruleBox->setVisible(!isBase);
		tabs->setTabVisible(tabs->count() - 1, isBase); // canvas properties are global only
		QJsonObject r = isBase ? QJsonObject() : rules[pg - 1].toObject(),
			    st = isBase ? base : r["style"].toObject();
		for (Field &f : fields) {
			const QString k = f.p->key;
			const bool optional = !isBase || f.p->def.isNull(), has = st.contains(k);
			f.on->setVisible(optional);
			f.on->setChecked(has);
			f.on->setToolTip(T(isBase ? "Field.Set" : "Field.Override"));
			f.w->setEnabled(has || !optional);
			// unset rule fields show the inherited base value; a font falls back to the message font
			QJsonValue v = has ? st[k] : base.contains(k) ? base[k] : f.p->def;
			f.set(v.isNull() && k == "name_font" ? base["font"] : v);
		}
		label->setText(r["label"].toString());
		enabled->setChecked(r["enabled"].toBool(true));
		match->setCurrentIndex(qBound(0, r["match"].toInt(), 5));
		value->setText(r["value"].toString());
		value->setPlaceholderText(MATCHES[match->currentIndex()][1]);
		value->setEnabled(match->currentIndex() != 0);
		hide->setChecked(r["hide"].toBool());
		loading = false;
	};
	auto storeRule = [&] {
		if (loading || page() < 1)
			return;
		QJsonObject r = rules[page() - 1].toObject();
		r["label"] = label->text();
		r["enabled"] = enabled->isChecked();
		r["match"] = match->currentIndex();
		r["value"] = value->text();
		r["hide"] = hide->isChecked();
		rules[page() - 1] = r;
		list->item(page())->setText(title(r));
		pushRules();
	};
	auto refresh = [&](int row) {
		list->clear();
		list->addItem(T("BaseStyle"));
		for (const QJsonValue r : rules)
			list->addItem(title(r.toObject()));
		list->setCurrentRow(qBound(0, row, (int)rules.size()));
	};

	QObject::connect(list, &QListWidget::currentRowChanged, load);
	QObject::connect(label, &QLineEdit::textEdited, storeRule);
	QObject::connect(value, &QLineEdit::textEdited, storeRule);
	for (QCheckBox *c : {enabled, hide})
		QObject::connect(c, &QCheckBox::toggled, storeRule);
	QObject::connect(match, &QComboBox::currentIndexChanged, [&](int i) {
		value->setPlaceholderText(MATCHES[i][1]);
		value->setEnabled(i != 0);
		storeRule();
	});

	auto *add = new QToolButton;
	add->setText(T("Rule.Add"));
	add->setPopupMode(QToolButton::InstantPopup);
	auto *menu = new QMenu(add);
	for (auto &t : TEMPLATES)
		menu->addAction(T(t[0]), [&, json = t[1], name = t[0]] {
			QJsonObject r = QJsonDocument::fromJson(json).object();
			r["label"] = T(name);
			rules.append(r);
			refresh(rules.size());
			pushRules();
		});
	add->setMenu(menu);
	auto button = [](const QString &text, auto fn) {
		auto *b = new QPushButton(text);
		QObject::connect(b, &QPushButton::clicked, fn);
		return b;
	};
	auto move = [&](int d) {
		int a = page() - 1, b = a + d;
		if (a < 0 || b < 0 || b >= rules.size())
			return;
		QJsonValue tmp = rules[a];
		rules[a] = rules[b];
		rules[b] = tmp;
		refresh(b + 1);
		pushRules();
	};
	auto *tools = new QHBoxLayout;
	tools->addWidget(add);
	tools->addWidget(button(T("Rule.Remove"), [&] {
		if (page() > 0) {
			rules.removeAt(page() - 1);
			refresh(page());
			pushRules();
		}
	}));
	tools->addWidget(button(T("Rule.Up"), [&] { move(-1); }));
	tools->addWidget(button(T("Rule.Down"), [&] { move(1); }));
	tools->addWidget(button(T("Rule.Reset"), [&] {
		if (page() == 0) { // back to defaults for every style property
			QStringList keys;
			for (const StyleProp &p : STYLE_PROPS)
				keys << p.key;
			commit({}, keys);
			base = settingsJson(settings);
		} else if (page() > 0) {
			QJsonObject r = rules[page() - 1].toObject();
			r.remove("style");
			rules[page() - 1] = r;
			pushRules();
		}
		load();
	}));

	auto *leftCol = new QVBoxLayout;
	leftCol->addWidget(list);
	leftCol->addLayout(tools);
	auto *midCol = new QVBoxLayout;
	midCol->addWidget(ruleBox);
	midCol->addWidget(tabs, 1);
	auto *previewCol = new QVBoxLayout;
	previewCol->addWidget(preview, 1);
	previewCol->addWidget(test);
	auto *body = new QHBoxLayout;
	body->addLayout(leftCol, 2);
	body->addLayout(midCol, 4);
	body->addLayout(previewCol, 3);
	auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	auto *root = new QVBoxLayout(&dlg);
	auto *hint = new QLabel(T("StyleRules.Hint"));
	hint->setWordWrap(true);
	root->addWidget(hint);
	root->addLayout(body, 1);
	root->addWidget(box);

	refresh(0);
	if (dlg.exec() != QDialog::Accepted) { // put back exactly what was there
		QStringList keys;
		for (obs_data_item_t *it = obs_data_first(settings); it; obs_data_item_next(&it))
			keys << obs_data_item_get_name(it);
		commit(QJsonDocument::fromJson(original).object(), keys);
	}
	commit({{"test_mode", originalTest}}); // test messages are only for previewing
	obs_data_release(settings);
}
