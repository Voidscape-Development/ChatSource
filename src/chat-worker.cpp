#include "chat-worker.hpp"

#include <algorithm>
#include <QBuffer>
#include <QtMath>
#include <cmath>
#include <QDateTime>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QSslSocket>
#include <QTime>
#include <QTimer>

static const char *DEFAULT_COLORS[] = {"#FF0000", "#0000FF", "#008000", "#B22222", "#FF7F50",
				       "#9ACD32", "#FF4500", "#2E8B57", "#DAA520", "#D2691E",
				       "#5F9EA0", "#1E90FF", "#FF69B4", "#8A2BE2", "#00FF7F"};

static qint64 now()
{
	return QDateTime::currentMSecsSinceEpoch();
}

const QImage &ChatImage::frame(qint64 ms, int h)
{
	if (scaledH != h) {
		scaled.clear();
		for (auto &f : frames)
			scaled << f.scaledToHeight(h, Qt::SmoothTransformation);
		scaledH = h;
	}
	qint64 t = total > 0 ? ms % total : 0;
	for (int i = 0; i < delays.size() - 1; i++)
		if ((t -= delays[i]) < 0)
			return scaled[i];
	return scaled.last();
}

/* -------------------------------------------------------------- style ---- */

const char *CANVAS_GROUP = "Group.Canvas";
static const char *TXT = "Group.Text", *NAM = "Group.Names", *BOX = "Group.Box", *CNV = CANVAS_GROUP;
using S = ChatStyle;
const QVector<StyleProp> STYLE_PROPS = {
	{"font", "Font", TXT, &S::font, QJsonObject{{"face", "Arial"}, {"size", 24}}},
	{"text_color", "TextColor", TXT, &S::text, "#FFFFFFFF"},
	{"bold", "MessageBold", TXT, &S::bold, false},
	{"scale", "TextScale", TXT, &S::scale, 100, 25, 400},
	{"letter_spacing", "LetterSpacing", TXT, &S::letterSpacing, 0, -5, 30},
	{"line_spacing", "LineSpacing", TXT, &S::lineSpacing, 0, 0, 40},
	{"outline", "Outline", TXT, &S::outlineOn, true},
	{"outline_color", "OutlineColor", TXT, &S::outline, "#FF000000"},
	{"outline_size", "OutlineSize", TXT, &S::outlineSize, 2, 1, 10},
	{"shadow", "Shadow", TXT, &S::shadowOn, false},
	{"shadow_color", "ShadowColor", TXT, &S::shadow, "#80000000"},
	{"shadow_x", "ShadowX", TXT, &S::shadowX, 2, -30, 30},
	{"shadow_y", "ShadowY", TXT, &S::shadowY, 2, -30, 30},
	{"shadow_blur", "ShadowBlur", TXT, &S::shadowBlur, 0, 0, 30},
	{"emote_scale", "EmoteScale", TXT, &S::emoteScale, 1.5, 0.25, 6},
	{"name_font", "NameFont", NAM, &S::nameFont, {}},
	{"user_colors", "UserColors", NAM, &S::userColors, true},
	{"name_color", "NameColor", NAM, &S::name, {}},
	{"name_min_light", "NameMinLight", NAM, &S::nameMinLight, 0, 0, 100},
	{"name_upper", "NameUpper", NAM, &S::nameUpper, false},
	{"name_pill", "NamePill", NAM, &S::namePill, "#00000000"},
	{"name_layout", "name_layout", NAM, &S::nameLayout, 0, 0, 1, "NameLayout.Inline|NameLayout.Stacked"},
	{"name_suffix", "NameSuffix", NAM, &S::nameSuffix, ":"},
	{"show_badges", "ShowBadges", NAM, &S::badges, true},
	{"badge_scale", "BadgeScale", NAM, &S::badgeScale, 1.0, 0.5, 3},
	{"timestamps", "Timestamps", NAM, &S::timestamps, false},
	{"time_format", "TimeFormat", NAM, &S::timeFormat, "HH:mm"},
	{"msg_bg_color", "MessageBackground", BOX, &S::bg, "#00000000"},
	{"gradient", "Gradient", BOX, &S::gradient, false},
	{"msg_bg_color2", "GradientEnd", BOX, &S::bg2, "#00000000"},
	{"gradient_angle", "GradientAngle", BOX, &S::gradientAngle, 90, 0, 359},
	{"highlight_color", "HighlightColor", BOX, &S::highlight, "#709146FF"},
	{"msg_border_width", "BorderWidth", BOX, &S::borderWidth, 0, 0, 20},
	{"msg_border_color", "BorderColor", BOX, &S::border, "#FFFFFFFF"},
	{"msg_radius", "CornerRadius", BOX, &S::radius, 0, 0, 100},
	{"msg_padding", "MessagePadding", BOX, &S::padding, 2, 0, 100},
	{"msg_margin", "MessageMargin", BOX, &S::margin, 0, 0, 500},
	{"box_shadow_color", "BoxShadow", BOX, &S::boxShadow, "#00000000"},
	{"box_shadow_blur", "BoxShadowBlur", BOX, &S::boxBlur, 8, 0, 40},
	{"accent_width", "AccentWidth", BOX, &S::accentWidth, 0, 0, 20},
	{"accent_side", "AccentSide", BOX, &S::accentSide, 0, 0, 3, "Side.Left|Side.Right|Side.Top|Side.Bottom"},
	{"accent_color", "AccentColor", BOX, &S::accent, {}},
	{"msg_opacity", "MessageOpacity", BOX, &S::opacity, 100, 0, 100},
	{"fit_width", "FitWidth", BOX, &S::fitWidth, false},
	{"align", "align", BOX, &S::align, 0, 0, 2, "Align.Left|Align.Center|Align.Right"},
	{"bg_color", "BackgroundColor", CNV, &S::canvas, "#00000000"},
	{"direction", "direction", CNV, &S::direction, 0, 0, 1, "Direction.Bottom|Direction.Top"},
	{"msg_spacing", "MessageSpacing", CNV, &S::spacing, 4, 0, 100},
	{"edge_fade", "EdgeFade", CNV, &S::edgeFade, 0, 0, 1000},
	{"animation", "animation", CNV, &S::anim, 1, 0, 4,
	 "Animation.None|Animation.Fade|Animation.Slide|Animation.SlideUp|Animation.Pop"},
	{"anim_ms", "AnimDuration", CNV, &S::animMs, 300, 50, 2000},
	{"exit_animation", "ExitAnimation", CNV, &S::exitAnim, 0, 0, 1, "Exit.Fade|Exit.Slide"},
};

QColor jsonColor(const QJsonValue &v)
{
	if (v.isString())
		return QColor(v.toString());
	auto c = (uint32_t)v.toDouble();
	return QColor(c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff, c >> 24);
}

QJsonValue obsColor(const QColor &c)
{
	return double((uint32_t)c.alpha() << 24 | c.blue() << 16 | c.green() << 8 | c.red());
}

QFont jsonFont(const QJsonValue &v)
{
	QFont f(v["face"].toString("Arial"));
	f.setPixelSize(qMax(4, v["size"].toInt(24)));
	f.setBold(v["flags"].toInt() & 1);
	f.setItalic(v["flags"].toInt() & 2);
	return f;
}

ChatStyle::ChatStyle()
{
	QJsonObject d;
	for (const StyleProp &p : STYLE_PROPS)
		if (!p.def.isNull())
			d[p.key] = p.def;
	read(d);
}

void ChatStyle::read(const QJsonObject &o)
{
	for (const StyleProp &p : STYLE_PROPS) {
		if (!o.contains(p.key))
			continue;
		const QJsonValue v = o[p.key];
		std::visit(
			[&](auto m) {
				auto &f = this->*m;
				using T = std::decay_t<decltype(f)>;
				if constexpr (std::is_same_v<T, QColor>)
					f = jsonColor(v);
				else if constexpr (std::is_same_v<T, QFont>)
					f = jsonFont(v);
				else if constexpr (std::is_same_v<T, QString>)
					f = v.toString();
				else if constexpr (std::is_same_v<T, bool>)
					f = v.toBool();
				else
					f = T(v.toDouble());
			},
			p.member);
	}
	hasNameFont |= o.contains("name_font");
}

QVector<ChatRule> parseRules(const QString &json)
{
	QVector<ChatRule> out;
	for (const QJsonValue v : QJsonDocument::fromJson(json.toUtf8()).array()) {
		if (!v["enabled"].toBool(true))
			continue;
		ChatRule r;
		r.match = ChatRule::Match(v["match"].toInt());
		QString val = v["value"].toString();
		for (const QString &x : val.split(',', Qt::SkipEmptyParts))
			r.values << x.trimmed();
		r.re = QRegularExpression(val, QRegularExpression::CaseInsensitiveOption);
		r.hide = v["hide"].toBool();
		r.style = v["style"].toObject();
		for (const StyleProp &p : STYLE_PROPS) // canvas properties are global only
			if (p.group == CANVAS_GROUP)
				r.style.remove(p.key);
		out << r;
	}
	return out;
}

// Cheap blur: shrink then smoothly scale back up
static QImage blurred(const QImage &img, int r)
{
	if (r <= 1)
		return img;
	QImage small = img.scaled(qMax(1, img.width() / r), qMax(1, img.height() / r), Qt::IgnoreAspectRatio,
				  Qt::SmoothTransformation);
	return small.scaled(img.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

/* ---------------------------------------------------------------- IRC ---- */

struct IrcMessage {
	QHash<QString, QString> tags;
	QString raw, prefix, cmd, trailing;
	QStringList params;
};

static QString unescapeTag(const QString &v)
{
	QString o;
	for (qsizetype i = 0; i < v.size(); i++) {
		if (v[i] != '\\' || i + 1 == v.size()) {
			o += v[i];
			continue;
		}
		QChar c = v[++i];
		if (c != 'r')
			o += c == ':' ? QChar(';') : c == 's' ? QChar(' ') : c == 'n' ? QChar('\n') : c;
	}
	return o;
}

static IrcMessage parseIrc(QString line)
{
	IrcMessage m;
	m.raw = line;
	if (line.startsWith('@')) {
		qsizetype sp = line.indexOf(' ');
		for (const QString &kv : line.mid(1, sp - 1).split(';')) {
			qsizetype eq = kv.indexOf('=');
			m.tags[kv.left(eq)] = eq < 0 ? QString() : unescapeTag(kv.mid(eq + 1));
		}
		line = line.mid(sp + 1);
	}
	if (line.startsWith(':')) {
		qsizetype sp = line.indexOf(' ');
		m.prefix = line.mid(1, sp - 1);
		line = line.mid(sp + 1);
	}
	qsizetype t = line.indexOf(" :");
	if (t >= 0) {
		m.trailing = line.mid(t + 2);
		line = line.left(t);
	}
	m.params = line.split(' ', Qt::SkipEmptyParts);
	if (!m.params.isEmpty())
		m.cmd = m.params.takeFirst();
	return m;
}

void ChatWorker::init()
{
	net = new QNetworkAccessManager(this);
	sock = new QSslSocket(this);
	auto retry = [this] {
		QTimer::singleShot(5000, this, [this] {
			if (sock->state() == QAbstractSocket::UnconnectedState)
				openSocket();
		});
	};
	connect(sock, &QAbstractSocket::disconnected, this, retry);
	connect(sock, &QAbstractSocket::errorOccurred, this, retry);
	connect(sock, &QAbstractSocket::connected, this, [this] {
		sock->write(QString("CAP REQ :twitch.tv/tags twitch.tv/commands\r\nPASS SCHMOOPIIE\r\n"
				    "NICK justinfan%1\r\nJOIN #%2\r\n")
				    .arg(QRandomGenerator::global()->bounded(10000, 99999))
				    .arg(cfg.channel)
				    .toUtf8());
	});
	connect(sock, &QIODevice::readyRead, this, [this] {
		buf += sock->readAll();
		for (qsizetype i; (i = buf.indexOf("\r\n")) >= 0; buf.remove(0, i + 2))
			handle(QString::fromUtf8(buf.left(i)));
	});

	fake = new QTimer(this);
	connect(fake, &QTimer::timeout, this, &ChatWorker::fakeChat);

	auto *tick = new QTimer(this);
	connect(tick, &QTimer::timeout, this, &ChatWorker::compose);
	tick->start(33);

	// Global badges and emotes
	getJson("https://api.ivr.fi/v2/twitch/badges/global", [this](const QJsonDocument &d) {
		for (const QJsonValue s : d.array())
			for (const QJsonValue v : s["versions"].toArray())
				globalBadges[s["set_id"].toString() + '/' + v["id"].toString()] =
					v["image_url_2x"].toString();
	});
	getJson("https://api.betterttv.net/3/cached/emotes/global", [this](const QJsonDocument &d) {
		for (const QJsonValue e : d.array())
			globalEmotes[e["code"].toString()] = {
				"https://cdn.betterttv.net/emote/" + e["id"].toString() + "/2x.webp", false, 0};
	});
	getJson("https://api.frankerfacez.com/v1/set/global", [this](const QJsonDocument &d) {
		for (const QJsonValue id : d["default_sets"].toArray())
			for (const QJsonValue e : d["sets"][QString::number(id.toInt())]["emoticons"].toArray()) {
				QJsonValue u = e["animated"].isObject() ? e["animated"] : e["urls"];
				globalEmotes[e["name"].toString()] = {(u["2"].isString() ? u["2"] : u["1"]).toString(),
								      false, 1};
			}
	});
	getJson("https://7tv.io/v3/emote-sets/global", [this](const QJsonDocument &d) {
		for (const QJsonValue e : d["emotes"].toArray())
			globalEmotes[e["name"].toString()] = {
				"https:" + e["data"]["host"]["url"].toString() + "/2x.webp",
				(e["flags"].toInt() & 1) || (e["data"]["flags"].toInt() & 256), 2};
	});
}

void ChatWorker::apply(const ChatConfig &c)
{
	if (!net)
		init();
	bool channelChanged = c.channel != cfg.channel;
	cfg = c;
	if (cfg.test)
		fake->start(qMax(100, cfg.testMs));
	else
		fake->stop();
	if (!channelChanged) { // rebuild every message so new styles and rules apply live
		auto old = std::move(msgs);
		msgs.clear();
		for (const auto &m : old)
			addChat(parseIrc(m.raw), m.kind == ChatMessage::Alert, m.born);
		dirty = true;
		return;
	}
	msgs.clear();
	roomId.clear();
	channelEmotes.clear();
	channelBadges.clear();
	ffzBadges.clear();
	sock->abort();
	if (!cfg.channel.isEmpty())
		openSocket();
}

void ChatWorker::openSocket()
{
	buf.clear();
	if (cfg.channel.isEmpty())
		return;
	if (QSslSocket::supportsSsl())
		sock->connectToHostEncrypted("irc.chat.twitch.tv", 6697);
	else
		sock->connectToHost("irc.chat.twitch.tv", 6667);
}

void ChatWorker::handle(const QString &line)
{
	IrcMessage m = parseIrc(line);
	auto removeIf = [this](auto pred) {
		msgs.erase(std::remove_if(msgs.begin(), msgs.end(), pred), msgs.end());
		dirty = true;
	};
	if (m.cmd == "PING") {
		sock->write("PONG :" + m.trailing.toUtf8() + "\r\n");
	} else if (m.cmd == "RECONNECT") {
		sock->disconnectFromHost();
	} else if (m.cmd == "ROOMSTATE" && m.tags.contains("room-id") && m.tags["room-id"] != roomId) {
		roomId = m.tags["room-id"];
		fetchChannel();
	} else if (m.cmd == "PRIVMSG") {
		addChat(m, false);
	} else if (m.cmd == "USERNOTICE" && cfg.alerts) {
		addChat(m, true);
	} else if (m.cmd == "CLEARCHAT") {
		QString uid = m.tags["target-user-id"];
		removeIf([&](const ChatMessage &x) { return m.trailing.isEmpty() || x.userId == uid; });
	} else if (m.cmd == "CLEARMSG") {
		QString id = m.tags["target-msg-id"];
		removeIf([&](const ChatMessage &x) { return x.id == id; });
	}
}

// Test mode: synthetic IRC lines that go through the same pipeline as real chat
void ChatWorker::fakeChat()
{
	static const char *users[] = {"Viewer42", "ModMan", "pixel_pal", "NightOwl", "xX_Gamer_Xx", "CozyCat"};
	static const char *badges[] = {"broadcaster/1", "moderator/1", "vip/1",  "subscriber/0", "premium/1",
				       "partner/1",     "turbo/1",     "bits/1", "founder/0"};
	static const char *texts[] = {
		"Kappa hello chat!",
		"that was insane EZ Clap",
		"\x01"
		"ACTION dances around\x01",
		"LUL KKona",
		"first time here, loving the stream so far! this message is long enough to wrap onto another line",
		"!uptime",
		"peepoHappy AYAYA",
		"GG"};
	auto *rng = QRandomGenerator::global();
	int u = rng->bounded(6), roll = rng->bounded(100), n = rng->bounded(3);
	QStringList b;
	while (n-- > 0)
		b << badges[rng->bounded(9)];
	QString text = texts[rng->bounded(8)];
	QString tags =
		QString("badges=%1;color=%2;display-name=%3;emotes=%4;id=fake%5;user-id=%6")
			.arg(b.join(','), DEFAULT_COLORS[u * 2], users[u], text.startsWith("Kappa") ? "25:0-4" : "")
			.arg(rng->generate())
			.arg(u);
	if (roll > 90)
		tags += ";first-msg=1";
	if (roll < 8)
		tags += ";system-msg=" + QString(users[u]) + "\\ssubscribed\\sfor\\s12\\smonths!";
	else if (roll < 15)
		tags += ";msg-id=highlighted-message";
	else if (roll < 25)
		tags += QString(";reply-parent-display-name=%1;reply-parent-user-login=%1;reply-parent-msg-body=GG")
				.arg(users[(u + 1) % 6]);
	handle(QString("@%1 :%2!%2@%2.tmi.twitch.tv %3 #test :%4")
		       .arg(tags, QString(users[u]).toLower(), roll < 8 ? "USERNOTICE" : "PRIVMSG", text));
}

/* ---------------------------------------------------------- providers ---- */

void ChatWorker::getJson(const QString &url, std::function<void(const QJsonDocument &)> cb)
{
	QNetworkRequest req{QUrl(url)};
	req.setHeader(QNetworkRequest::UserAgentHeader, "ChatSource");
	QNetworkReply *r = net->get(req);
	connect(r, &QNetworkReply::finished, this, [this, r, cb, room = roomId] {
		r->deleteLater();
		if (r->error() == QNetworkReply::NoError && (room.isEmpty() || room == roomId))
			cb(QJsonDocument::fromJson(r->readAll()));
	});
}

void ChatWorker::fetchChannel()
{
	getJson("https://api.ivr.fi/v2/twitch/badges/channel?login=" + cfg.channel, [this](const QJsonDocument &d) {
		for (const QJsonValue s : d.array())
			for (const QJsonValue v : s["versions"].toArray())
				channelBadges[s["set_id"].toString() + '/' + v["id"].toString()] =
					v["image_url_2x"].toString();
	});
	getJson("https://api.betterttv.net/3/cached/users/twitch/" + roomId, [this](const QJsonDocument &d) {
		for (const char *key : {"channelEmotes", "sharedEmotes"})
			for (const QJsonValue e : d[key].toArray())
				channelEmotes[e["code"].toString()] = {
					"https://cdn.betterttv.net/emote/" + e["id"].toString() + "/2x.webp", false, 0};
	});
	getJson("https://api.frankerfacez.com/v1/room/id/" + roomId, [this](const QJsonDocument &d) {
		QJsonValue room = d["room"];
		if (room["mod_urls"].isObject())
			ffzBadges["moderator"] = room["mod_urls"]["2"].toString(room["mod_urls"]["1"].toString());
		if (room["vip_badge"].isObject())
			ffzBadges["vip"] = room["vip_badge"]["2"].toString(room["vip_badge"]["1"].toString());
		for (const QJsonValue set : d["sets"].toObject())
			for (const QJsonValue e : set["emoticons"].toArray()) {
				QJsonValue u = e["animated"].isObject() ? e["animated"] : e["urls"];
				channelEmotes[e["name"].toString()] = {(u["2"].isString() ? u["2"] : u["1"]).toString(),
								       false, 1};
			}
	});
	getJson("https://7tv.io/v3/users/twitch/" + roomId, [this](const QJsonDocument &d) {
		for (const QJsonValue e : d["emote_set"]["emotes"].toArray())
			channelEmotes[e["name"].toString()] = {
				"https:" + e["data"]["host"]["url"].toString() + "/2x.webp",
				(e["flags"].toInt() & 1) || (e["data"]["flags"].toInt() & 256), 2};
	});
}

std::shared_ptr<ChatImage> ChatWorker::image(const QString &url)
{
	auto &img = images[url];
	if (!img)
		fetchImage(url, img = std::make_shared<ChatImage>(), 0);
	return img;
}

// Downloads can fail transiently (e.g. dropped HTTP/2 streams): retry so badges and emotes don't stay blank
void ChatWorker::fetchImage(const QString &url, std::shared_ptr<ChatImage> img, int tries)
{
	QNetworkRequest req{QUrl(url)};
	req.setHeader(QNetworkRequest::UserAgentHeader, "ChatSource");
	QNetworkReply *r = net->get(req);
	connect(r, &QNetworkReply::finished, this, [this, r, url, img, tries] {
		r->deleteLater();
		QByteArray data = r->readAll();
		QBuffer b(&data);
		QImageReader rd(&b);
		for (QImage f; img->frames.size() < 1000 && rd.read(&f);) {
			img->frames << f.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			img->delays << (rd.nextImageDelay() > 10 ? rd.nextImageDelay() : 100);
			img->total += img->delays.last();
		}
		if (img->frames.isEmpty() && tries < 4)
			QTimer::singleShot(1000 << tries, this, [=] { fetchImage(url, img, tries + 1); });
		relayout = true;
	});
}

const ChatWorker::Emote *ChatWorker::findEmote(const QString &word) const
{
	const bool on[] = {cfg.bttv, cfg.ffz, cfg.stv};
	for (auto *map : {&channelEmotes, &globalEmotes}) {
		auto it = map->constFind(word);
		if (it != map->cend() && on[it->provider])
			return &*it;
	}
	return nullptr;
}

QString ChatWorker::badgeUrl(const QString &badge) const
{
	QString set = badge.section('/', 0, 0);
	if (cfg.ffz && ffzBadges.contains(set))
		return ffzBadges[set];
	return channelBadges.value(badge, globalBadges.value(badge));
}

/* ----------------------------------------------------------- messages ---- */

void ChatWorker::addWords(QVector<ChatToken> &out, const QString &text, const QColor &c, bool bold, bool italic,
			  const QString &emotesTag, const QString &skipWord)
{
	QHash<qsizetype, QString> twitch; // code point offset -> emote id
	for (const QString &e : emotesTag.split('/', Qt::SkipEmptyParts))
		for (const QString &r : e.section(':', 1).split(','))
			twitch[r.section('-', 0, 0).toLongLong()] = e.section(':', 0, 0);

	const QList<uint> cps = text.toUcs4();
	for (qsizetype i = 0, start = 0; i <= cps.size(); i++) {
		if (i < cps.size() && cps[i] != ' ')
			continue;
		QString w = QString::fromUcs4(reinterpret_cast<const char32_t *>(cps.data()) + start, i - start);
		ChatToken t{ChatToken::Image, {}, c, bold, italic};
		if (w.isEmpty() || (start == 0 && w.compare(skipWord, Qt::CaseInsensitive) == 0)) {
			start = i + 1;
			continue;
		}
		if (twitch.contains(start)) {
			t.text = "https://static-cdn.jtvnw.net/emoticons/v2/" + twitch[start] + "/default/dark/2.0";
		} else if (const Emote *e = findEmote(w)) {
			t.text = e->url;
			t.zeroWidth = e->zeroWidth;
		} else {
			t.type = ChatToken::Text;
			t.text = w;
		}
		out << t;
		start = i + 1;
	}
}

void ChatWorker::addChat(const IrcMessage &m, bool alert, qint64 born)
{
	const auto &t = m.tags;
	QString login = m.prefix.section('!', 0, 0), text = m.trailing;
	bool action = text.startsWith("\x01"
				      "ACTION ");
	if (action)
		text = text.mid(8).remove(QChar(1));
	if (!alert && (cfg.ignored.contains(login, Qt::CaseInsensitive) || (cfg.hideCommands && text.startsWith('!'))))
		return;
	QString display = t["display-name"].isEmpty() ? login : t["display-name"],
		parent = t["reply-parent-display-name"];
	QStringList badgeSets, kinds;
	for (const QString &b : t["badges"].split(',', Qt::SkipEmptyParts))
		badgeSets << b.section('/', 0, 0);
	const bool hl = t["msg-id"] == "highlighted-message";
	const bool flags[] = {alert, hl, action, !parent.isEmpty(), t["first-msg"] == "1"};
	for (int i = 0; i < 5; i++)
		if (flags[i])
			kinds << QStringList{"alert", "highlight", "action", "reply", "first"}[i];

	ChatMessage msg;
	msg.id = t["id"];
	msg.userId = t["user-id"];
	msg.raw = m.raw;
	msg.born = born ? born : now();
	msg.kind = alert ? ChatMessage::Alert : hl ? ChatMessage::Highlight : ChatMessage::Normal;
	ChatStyle &st = msg.st = cfg.style;
	for (const ChatRule &r : cfg.rules) {
		auto any = [&](const QStringList &hay) {
			for (const QString &v : r.values)
				if (r.match == ChatRule::Keyword ? text.contains(v, Qt::CaseInsensitive)
								 : hay.contains(v, Qt::CaseInsensitive))
					return true;
			return false;
		};
		bool hit = r.match == ChatRule::Everyone || (r.match == ChatRule::Badge && any(badgeSets)) ||
			   (r.match == ChatRule::User && any({login, display})) ||
			   (r.match == ChatRule::Keyword && any({})) || (r.match == ChatRule::Type && any(kinds)) ||
			   (r.match == ChatRule::Regex && r.re.isValid() && r.re.match(text).hasMatch());
		if (!hit)
			continue;
		if (r.hide)
			return;
		st.read(r.style);
	}
	QColor name = st.name.isValid()      ? st.name
		      : !st.userColors       ? st.text
		      : t["color"].isEmpty() ? QColor(DEFAULT_COLORS[qHash(login) % 15])
					     : QColor(t["color"]);
	if (name.lightness() < st.nameMinLight * 255 / 100) // keep dark Twitch name colors readable
		name = QColor::fromHsl(name.hslHue(), name.hslSaturation(), st.nameMinLight * 255 / 100, name.alpha());
	msg.accent = st.accent.isValid() ? st.accent : name;
	QColor dim = st.text;
	dim.setAlphaF(0.6f);
	auto &tk = msg.tokens;

	if (alert) {
		addWords(tk, t["system-msg"], st.text, true, false);
		if (!text.isEmpty())
			tk << ChatToken{ChatToken::Break};
	}
	if (cfg.replies && !parent.isEmpty()) {
		QString body = t["reply-parent-msg-body"];
		addWords(tk,
			 QString(QChar(0x21AA)) + " @" + parent + ": " +
				 (body.size() > 60 ? body.left(57) + "..." : body),
			 dim, false, true);
		tk << ChatToken{ChatToken::Break};
	}
	if (!alert || !text.isEmpty()) {
		if (st.timestamps)
			tk << ChatToken{ChatToken::Text,
					QDateTime::fromMSecsSinceEpoch(msg.born).toString(st.timeFormat), dim};
		if (st.badges)
			for (const QString &b : t["badges"].split(',', Qt::SkipEmptyParts))
				if (QString url = badgeUrl(b); !url.isEmpty())
					tk << ChatToken{ChatToken::Image, url, {}, false, false, false, true};
		tk << ChatToken{ChatToken::Text,
				(st.nameUpper ? display.toUpper() : display) + (action ? "" : st.nameSuffix),
				name,
				true,
				false,
				false,
				false,
				true};
		if (st.nameLayout == 1)
			tk << ChatToken{ChatToken::Break};
		addWords(tk, text, action ? name : st.text, st.bold, action, t["emotes"],
			 parent.isEmpty() ? QString() : '@' + t["reply-parent-user-login"]);
	}

	msgs.push_back(std::move(msg));
	layout(msgs.back());
	while (msgs.size() > (size_t)qMax(1, cfg.maxMsgs))
		msgs.pop_front();
	dirty = true;
}

/* ---------------------------------------------------------- rendering ---- */

void ChatWorker::layout(ChatMessage &m)
{
	struct Item {
		const ChatToken *t;
		std::shared_ptr<ChatImage> img;
		int x, w, h, line;
	};
	const ChatStyle &s = m.st;
	auto sized = [&](QFont f) {
		f.setPixelSize(qMax(4, qRound(f.pixelSize() * s.scale / 100.0)));
		f.setLetterSpacing(QFont::AbsoluteSpacing, s.letterSpacing);
		return f;
	};
	const QFont font = sized(s.font), nameFont = s.hasNameFont ? sized(s.nameFont) : font;
	auto fontFor = [&](const ChatToken &t) {
		QFont f = t.name ? nameFont : font;
		f.setBold(t.bold || f.bold());
		f.setItalic(t.italic || f.italic());
		return f;
	};
	QFontMetrics fm(font);
	const int fh = fm.height(), eh = qRound(fh * s.emoteScale), space = fm.horizontalAdvance(' ');
	const int pill = s.namePill.alpha() ? qMax(3, fh / 4) : 0, aw = s.accentWidth;
	const int L = s.padding + (s.accentSide == 0 ? aw : 0), R = s.padding + (s.accentSide == 1 ? aw : 0),
		  Tp = s.padding + (s.accentSide == 2 ? aw : 0), B = s.padding + (s.accentSide == 3 ? aw : 0);
	const int avail = qMax(1, cfg.width - 2 * s.margin), inner = qMax(1, avail - L - R);
	QVector<Item> items;
	QVector<int> lineH{fh}, lineW{0};

	for (const ChatToken &t : m.tokens) {
		if (t.type == ChatToken::Break) {
			lineH << fh;
			lineW << 0;
			continue;
		}
		Item it{&t, nullptr, 0, 0, fh, 0};
		if (t.type == ChatToken::Image) {
			it.img = image(t.text);
			it.h = t.badge ? qRound(fh * s.badgeScale) : eh;
			const auto &f = it.img->frames;
			it.w = f.isEmpty() ? 0 : f[0].width() * it.h / qMax(1, f[0].height());
			if (t.zeroWidth && !items.isEmpty() && items.last().line == lineW.size() - 1) {
				const Item &base = items.last();
				it.x = base.x + (base.w - it.w) / 2;
				it.line = base.line;
				items << it;
				continue;
			}
		} else {
			QFontMetrics tm(fontFor(t));
			it.w = tm.horizontalAdvance(t.text) + (t.name ? 2 * pill : 0);
			it.h = tm.height();
		}
		if (it.w <= 0)
			continue;
		int x = lineW.last() ? lineW.last() + (items.last().t->badge ? 3 : space) : 0;
		if (x > 0 && x + it.w > inner) {
			lineH << fh;
			lineW << 0;
			x = 0;
		}
		it.x = x;
		it.line = int(lineW.size() - 1);
		lineW.last() = x + it.w;
		lineH.last() = qMax(lineH.last(), it.h);
		items << it;
	}

	QVector<int> lineY{0};
	for (int h : lineH)
		lineY << lineY.last() + h + s.lineSpacing;
	const int contentW = s.fitWidth ? *std::max_element(lineW.begin(), lineW.end()) : inner;
	m.boxW = s.fitWidth ? contentW + L + R : avail;
	m.boxH = lineY.last() - s.lineSpacing + Tp + B;
	m.ext = s.boxShadow.alpha() ? s.boxBlur + 2 : 0;
	m.cache = QImage(m.boxW + 2 * m.ext, m.boxH + 2 * m.ext, QImage::Format_ARGB32_Premultiplied);
	m.cache.fill(Qt::transparent);
	m.anims.clear();
	auto layer = [&] {
		QImage l(m.cache.size(), QImage::Format_ARGB32_Premultiplied);
		l.fill(Qt::transparent);
		return l;
	};
	const auto hints = QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform;

	QPainter p(&m.cache);
	p.setRenderHints(hints);
	const QRectF box(m.ext, m.ext, m.boxW, m.boxH);
	QPainterPath shape;
	shape.addRoundedRect(box, s.radius, s.radius);
	if (m.ext) {
		QImage sh = layer();
		QPainter q(&sh);
		q.setRenderHints(hints);
		q.fillPath(shape.translated(0, s.boxBlur / 3.0), s.boxShadow);
		q.end();
		p.drawImage(0, 0, blurred(sh, s.boxBlur));
	}
	const QColor bg = m.kind == ChatMessage::Normal ? s.bg : s.highlight;
	if (s.gradient) {
		const double a = qDegreesToRadians(double(s.gradientAngle)), dx = std::cos(a), dy = std::sin(a);
		const QPointF d = QPointF(dx, dy) * (std::abs(m.boxW * dx) + std::abs(m.boxH * dy)) / 2;
		QLinearGradient g(box.center() - d, box.center() + d);
		g.setColorAt(0, bg);
		g.setColorAt(1, s.bg2);
		p.fillPath(shape, g);
	} else {
		p.fillPath(shape, bg);
	}
	if (aw > 0) {
		p.setClipPath(shape);
		const QRectF bars[] = {{box.left(), box.top(), (qreal)aw, box.height()},
				       {box.right() - aw, box.top(), (qreal)aw, box.height()},
				       {box.left(), box.top(), box.width(), (qreal)aw},
				       {box.left(), box.bottom() - aw, box.width(), (qreal)aw}};
		p.fillRect(bars[qBound(0, s.accentSide, 3)], m.accent);
		p.setClipping(false);
	}
	if (s.borderWidth > 0) {
		const qreal h = s.borderWidth / 2.0;
		p.setPen(QPen(s.border, s.borderWidth));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(box.adjusted(h, h, -h, -h), qMax(0.0, s.radius - h), qMax(0.0, s.radius - h));
	}

	auto pos = [&](const Item &it) {
		return QPoint(m.ext + L + it.x + (contentW - lineW[it.line]) * s.align / 2,
			      m.ext + Tp + lineY[it.line] + (lineH[it.line] - it.h) / 2);
	};
	// pass 0: blurred text shadow layer, pass 1: name pills, outlines and text
	QImage shadowLayer = s.shadowOn ? layer() : QImage();
	for (int pass = s.shadowOn ? 0 : 1; pass < 2; pass++) {
		QPainter q;
		if (pass == 0) {
			q.begin(&shadowLayer);
			q.setRenderHints(hints);
		}
		QPainter &d = pass == 0 ? q : p;
		for (const Item &it : items) {
			if (it.img)
				continue;
			const QFont f = fontFor(*it.t);
			const int pp = it.t->name ? pill : 0;
			QPoint o = pos(it) + (pass == 0 ? QPoint(s.shadowX, s.shadowY) : QPoint());
			if (pass == 1 && pp) {
				d.setPen(Qt::NoPen);
				d.setBrush(s.namePill);
				d.drawRoundedRect(QRect(o, QSize(it.w, it.h)), it.h / 3.0, it.h / 3.0);
			}
			const QPointF base(o.x() + pp, o.y() + QFontMetrics(f).ascent());
			if (s.outlineOn && s.outlineSize > 0) {
				QPainterPath path;
				path.addText(base, f, it.t->text);
				d.strokePath(path, QPen(pass == 0 ? s.shadow : s.outline, s.outlineSize * 2.0,
							Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			}
			d.setFont(f);
			d.setPen(pass == 0 ? s.shadow : it.t->color);
			d.drawText(base, it.t->text);
		}
		if (pass == 0) {
			q.end();
			p.drawImage(0, 0, blurred(shadowLayer, s.shadowBlur));
		}
	}
	for (const Item &it : items) {
		if (!it.img)
			continue;
		const QRect r(pos(it), QSize(it.w, it.h));
		if (it.img->frames.size() > 1)
			m.anims << ChatMessage::Anim{r, it.img};
		else if (!it.img->frames.isEmpty())
			p.drawImage(r, it.img->frames[0]);
	}
}

void ChatWorker::compose()
{
	const ChatStyle &s = cfg.style;
	const qint64 t = now(), fadeMs = cfg.fadeSec * 1000LL, animMs = qMax(1, s.animMs);
	const bool top = s.direction == 1;
	if (relayout) {
		for (auto &m : msgs)
			layout(m);
		relayout = false;
		dirty = true;
	}
	while (fadeMs > 0 && !msgs.empty() && t - msgs.front().born > fadeMs + animMs) {
		msgs.pop_front();
		dirty = true;
	}
	bool animating = false;
	for (const auto &m : msgs)
		animating |= (s.anim && t - m.born < animMs) || (fadeMs > 0 && t - m.born > fadeMs) ||
			     !m.anims.isEmpty();
	// Keep drawing one frame past the end of an animation so it settles fully opaque and in place
	if (!dirty && !animating && !animated)
		return;
	dirty = false;
	animated = animating;

	QImage canvas(qMax(1, cfg.width), qMax(1, cfg.height), QImage::Format_ARGB32_Premultiplied);
	canvas.fill(s.canvas);
	QPainter p(&canvas);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	int y = top ? 0 : cfg.height;
	for (auto it = msgs.rbegin(); it != msgs.rend() && (top ? y < cfg.height : y > 0); ++it) {
		const qint64 age = t - it->born;
		const int h = it->boxH, side = it->st.align == 2 ? 60 : -60;
		double a = it->st.opacity / 100.0, dx = 0, dy = 0, sc = 1;
		if (s.anim && age < animMs) {
			const double k = double(age) / animMs, e = 1 - std::pow(1 - k, 3);
			a *= k;
			dx = s.anim == 2 ? (1 - e) * side : 0;
			dy = s.anim == 3 ? (1 - e) * (top ? -h : h) : 0;
			sc = s.anim == 4 ? 0.6 + 0.4 * e : 1;
		}
		if (fadeMs > 0 && age > fadeMs) {
			const double k = qMin(1.0, double(age - fadeMs) / animMs);
			a *= 1 - k;
			dx += s.exitAnim == 1 ? k * k * side : 0;
		}
		const double bx = it->st.margin + (cfg.width - 2 * it->st.margin - it->boxW) * it->st.align / 2.0 + dx;
		const double by = (top ? y : y - h) + dy;
		y += top ? h + s.spacing : -(h + s.spacing);
		p.save();
		p.setOpacity(a);
		p.translate(bx + it->boxW / 2.0, by + h / 2.0);
		p.scale(sc, sc);
		p.translate(-it->boxW / 2.0 - it->ext, -h / 2.0 - it->ext);
		p.drawImage(0, 0, it->cache);
		for (const auto &an : it->anims)
			p.drawImage(an.rect.topLeft(), an.img->frame(t, an.rect.height()));
		p.restore();
	}
	if (s.edgeFade > 0) { // fade out the oldest edge
		const int far = top ? cfg.height : 0;
		QLinearGradient g(0, far, 0, far + (top ? -s.edgeFade : s.edgeFade));
		g.setColorAt(0, Qt::transparent);
		g.setColorAt(1, Qt::black);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.fillRect(canvas.rect(), g);
	}
	p.end();
	onFrame(canvas);
}
