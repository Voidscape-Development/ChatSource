#include "style-editor.hpp"

#include <obs-module.h>
#include <algorithm>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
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
static const char *COLORS[][2] = {{"name_color", "Rule.NameColor"},
				  {"text_color", "Rule.TextColor"},
				  {"bg_color", "Rule.Background"},
				  {"accent_color", "Rule.Accent"}};
static const char *MATCHES[][2] = {{"Match.Everyone", ""},
				   {"Match.Badge", "moderator, vip, subscriber"},
				   {"Match.User", "username, another_user"},
				   {"Match.Keyword", "word, another word"},
				   {"Match.Type", "highlight, alert, action, reply, first"},
				   {"Match.Regex", "https?://\\S+"}};
static const char *TEMPLATES[][2] = {
	{"Template.Blank", R"({"match":0})"},
	{"Template.Broadcaster", R"({"match":1,"value":"broadcaster","accent_color":"#ffe91916","bold":true})"},
	{"Template.Mods", R"({"match":1,"value":"moderator","accent_color":"#ff00ad03"})"},
	{"Template.VIPs", R"({"match":1,"value":"vip","accent_color":"#ffe005b9"})"},
	{"Template.Subs", R"({"match":1,"value":"subscriber, founder","accent_color":"#ff8205b4"})"},
	{"Template.First", R"({"match":4,"value":"first","bg_color":"#6000a0ff"})"},
	{"Template.Links", R"({"match":5,"value":"https?://\\S+","hide":true})"},
};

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

/* ------------------------------------------------------- rule editor ---- */

static void setRules(obs_source_t *src, const QJsonArray &rules, bool test)
{
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "rules", QJsonDocument(rules).toJson(QJsonDocument::Compact).constData());
	obs_data_set_bool(d, "test_mode", test);
	obs_source_update(src, d);
	obs_data_release(d);
}

void openStyleEditor(obs_source_t *src, std::function<QImage()> grab)
{
	obs_data_t *s = obs_source_get_settings(src);
	const QJsonArray original = QJsonDocument::fromJson(obs_data_get_string(s, "rules")).array();
	const bool originalTest = obs_data_get_bool(s, "test_mode");
	obs_data_release(s);
	QJsonArray rules = original;

	QDialog dlg(QApplication::activeWindow());
	dlg.setWindowTitle(T("StyleRules"));
	dlg.resize(1000, 520);
	auto *test = new QCheckBox(T("Preview.Test"));
	test->setChecked(originalTest);
	auto push = [&] {
		setRules(src, rules, test->isChecked());
	};
	QObject::connect(test, &QCheckBox::toggled, push);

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
	auto *list = new QListWidget;
	auto *panel = new QWidget;
	auto *form = new QFormLayout(panel);
	auto *label = new QLineEdit;
	auto *enabled = new QCheckBox;
	auto *match = new QComboBox;
	auto *value = new QLineEdit;
	auto *bold = new QCheckBox;
	auto *hide = new QCheckBox;
	auto *scale = new QSpinBox;
	scale->setRange(25, 400);
	scale->setSuffix("%");
	for (auto &m : MATCHES)
		match->addItem(T(m[0]));
	form->addRow(T("Rule.Label"), label);
	form->addRow(T("Rule.Enabled"), enabled);
	form->addRow(T("Rule.Match"), match);
	form->addRow(T("Rule.Value"), value);
	struct ColorField {
		QCheckBox *on;
		QPushButton *btn;
		QColor c;
	} colors[4];
	for (int i = 0; i < 4; i++) {
		colors[i] = {new QCheckBox, new QPushButton, Qt::white};
		auto *row = new QHBoxLayout;
		row->addWidget(colors[i].on);
		row->addWidget(colors[i].btn, 1);
		form->addRow(T(COLORS[i][1]), row);
	}
	form->addRow(T("Rule.Bold"), bold);
	form->addRow(T("Rule.Scale"), scale);
	form->addRow(T("Rule.Hide"), hide);

	bool loading = false;
	auto title = [](const QJsonObject &r) {
		QString l = r["label"].toString();
		return (l.isEmpty() ? T(MATCHES[qBound(0, r["match"].toInt(), 5)][0]) + ' ' + r["value"].toString()
				    : l) +
		       (r["enabled"].toBool(true) ? "" : " (" + T("Rule.Off") + ")");
	};
	auto paint = [](ColorField &f) {
		f.btn->setEnabled(f.on->isChecked());
		f.btn->setText(f.c.name(QColor::HexArgb));
		f.btn->setStyleSheet(QString("background-color: rgba(%1,%2,%3,%4); color: %5")
					     .arg(f.c.red())
					     .arg(f.c.green())
					     .arg(f.c.blue())
					     .arg(f.c.alpha())
					     .arg(f.c.lightness() > 128 ? "black" : "white"));
	};
	auto refresh = [&](int row) {
		list->clear();
		for (const QJsonValue r : rules)
			list->addItem(title(r.toObject()));
		list->setCurrentRow(qMin(row, (int)rules.size() - 1));
		panel->setEnabled(!rules.isEmpty());
	};
	auto load = [&] {
		int row = list->currentRow();
		if (row < 0)
			return;
		loading = true;
		QJsonObject r = rules[row].toObject();
		label->setText(r["label"].toString());
		enabled->setChecked(r["enabled"].toBool(true));
		match->setCurrentIndex(qBound(0, r["match"].toInt(), 5));
		value->setText(r["value"].toString());
		value->setPlaceholderText(MATCHES[match->currentIndex()][1]);
		value->setEnabled(match->currentIndex() != 0);
		for (int i = 0; i < 4; i++) {
			QColor c(r[COLORS[i][0]].toString());
			colors[i].on->setChecked(c.isValid());
			colors[i].c = c.isValid() ? c : colors[i].c;
			paint(colors[i]);
		}
		bold->setChecked(r["bold"].toBool());
		hide->setChecked(r["hide"].toBool());
		scale->setValue(r["scale"].toInt(100));
		loading = false;
	};
	auto store = [&] {
		int row = list->currentRow();
		if (loading || row < 0)
			return;
		QJsonObject r{{"label", label->text()},         {"enabled", enabled->isChecked()},
			      {"match", match->currentIndex()}, {"value", value->text()},
			      {"bold", bold->isChecked()},      {"hide", hide->isChecked()},
			      {"scale", scale->value()}};
		for (int i = 0; i < 4; i++)
			r[COLORS[i][0]] = colors[i].on->isChecked() ? colors[i].c.name(QColor::HexArgb) : "";
		rules[row] = r;
		list->item(row)->setText(title(r));
		push(); // live preview in OBS while editing
	};

	QObject::connect(list, &QListWidget::currentRowChanged, load);
	QObject::connect(label, &QLineEdit::textEdited, store);
	QObject::connect(value, &QLineEdit::textEdited, store);
	QObject::connect(scale, &QSpinBox::valueChanged, store);
	for (QCheckBox *c : {enabled, bold, hide})
		QObject::connect(c, &QCheckBox::toggled, store);
	QObject::connect(match, &QComboBox::currentIndexChanged, [&](int i) {
		value->setPlaceholderText(MATCHES[i][1]);
		value->setEnabled(i != 0);
		store();
	});
	for (auto &f : colors) {
		QObject::connect(f.on, &QCheckBox::toggled, [&] {
			paint(f);
			store();
		});
		QObject::connect(f.btn, &QPushButton::clicked, [&] {
			QColor c = QColorDialog::getColor(f.c, &dlg, {}, QColorDialog::ShowAlphaChannel);
			if (!c.isValid())
				return;
			f.c = c;
			paint(f);
			store();
		});
	}

	auto *add = new QToolButton;
	add->setText(T("Rule.Add"));
	add->setPopupMode(QToolButton::InstantPopup);
	auto *menu = new QMenu(add);
	for (auto &t : TEMPLATES)
		menu->addAction(T(t[0]), [&, json = t[1], name = t[0]] {
			QJsonObject r = QJsonDocument::fromJson(json).object();
			r["label"] = T(name);
			rules.append(r);
			refresh(rules.size() - 1);
			push();
		});
	add->setMenu(menu);
	auto button = [](const QString &text, auto fn) {
		auto *b = new QPushButton(text);
		QObject::connect(b, &QPushButton::clicked, fn);
		return b;
	};
	auto move = [&](int d) {
		int a = list->currentRow(), b = a + d;
		if (a < 0 || b < 0 || b >= rules.size())
			return;
		QJsonValue tmp = rules[a];
		rules[a] = rules[b];
		rules[b] = tmp;
		refresh(b);
		push();
	};
	auto *tools = new QHBoxLayout;
	tools->addWidget(add);
	tools->addWidget(button(T("Rule.Remove"), [&] {
		if (int row = list->currentRow(); row >= 0) {
			rules.removeAt(row);
			refresh(row);
			push();
		}
	}));
	tools->addWidget(button(T("Rule.Up"), [&] { move(-1); }));
	tools->addWidget(button(T("Rule.Down"), [&] { move(1); }));

	auto *leftCol = new QVBoxLayout;
	leftCol->addWidget(list);
	leftCol->addLayout(tools);
	auto *body = new QHBoxLayout;
	body->addLayout(leftCol, 2);
	body->addWidget(panel, 3);
	auto *previewCol = new QVBoxLayout;
	previewCol->addWidget(preview, 1);
	previewCol->addWidget(test);
	body->addLayout(previewCol, 3);
	auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	auto *root = new QVBoxLayout(&dlg);
	auto *hint = new QLabel(T("StyleRules.Hint"));
	hint->setWordWrap(true);
	root->addWidget(hint);
	root->addLayout(body);
	root->addWidget(box);

	refresh(0);
	load();
	if (dlg.exec() != QDialog::Accepted)
		rules = original;
	setRules(src, rules, originalTest); // test messages are only for previewing
}
