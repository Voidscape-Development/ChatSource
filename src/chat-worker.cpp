#include "chat-worker.hpp"

#include <algorithm>
#include <QBuffer>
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
		auto col = [&](const char *k) {
			return QColor(v[k].toString());
		};
		r.name = col("name_color");
		r.text = col("text_color");
		r.bg = col("bg_color");
		r.accent = col("accent_color");
		r.bold = v["bold"].toBool();
		r.hide = v["hide"].toBool();
		r.scale = v["scale"].toInt(100);
		out << r;
	}
	return out;
}

/* ---------------------------------------------------------------- IRC ---- */

struct IrcMessage {
	QHash<QString, QString> tags;
	QString prefix, cmd, trailing;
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
	relayout = true;
	if (cfg.test)
		fake->start(qMax(100, cfg.testMs));
	else
		fake->stop();
	if (!channelChanged)
		return;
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

void ChatWorker::addChat(const IrcMessage &m, bool alert)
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
	msg.born = now();
	msg.kind = alert ? ChatMessage::Alert : hl ? ChatMessage::Highlight : ChatMessage::Normal;
	QColor name = !cfg.userColors        ? cfg.text
		      : t["color"].isEmpty() ? QColor(DEFAULT_COLORS[qHash(login) % 15])
					     : QColor(t["color"]);
	QColor textColor = cfg.text;
	bool bold = false;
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
		name = r.name.isValid() ? r.name : name;
		textColor = r.text.isValid() ? r.text : textColor;
		msg.bg = r.bg.isValid() ? r.bg : msg.bg;
		msg.accent = r.accent.isValid() ? r.accent : msg.accent;
		msg.scale = r.scale != 100 ? r.scale / 100.0 : msg.scale;
		bold |= r.bold;
	}
	if (!msg.accent.isValid())
		msg.accent = name;
	auto &tk = msg.tokens;

	if (alert) {
		addWords(tk, t["system-msg"], textColor, true, false);
		if (!text.isEmpty())
			tk << ChatToken{ChatToken::Break};
	}

	QColor dim = textColor;
	dim.setAlphaF(0.6f);
	if (cfg.replies && !parent.isEmpty()) {
		QString body = t["reply-parent-msg-body"];
		addWords(tk,
			 QString(QChar(0x21AA)) + " @" + parent + ": " +
				 (body.size() > 60 ? body.left(57) + "..." : body),
			 dim, false, true);
		tk << ChatToken{ChatToken::Break};
	}

	if (!alert || !text.isEmpty()) {
		if (cfg.timestamps)
			tk << ChatToken{ChatToken::Text, QTime::currentTime().toString(cfg.timeFormat), dim};
		if (cfg.badges)
			for (const QString &b : t["badges"].split(',', Qt::SkipEmptyParts))
				if (QString url = badgeUrl(b); !url.isEmpty())
					tk << ChatToken{ChatToken::Image, url, {}, false, false, false, true};
		tk << ChatToken{ChatToken::Text, display + (action ? "" : cfg.nameSuffix), name, true};
		if (cfg.stacked)
			tk << ChatToken{ChatToken::Break};
		addWords(tk, text, action ? name : textColor, bold, action, t["emotes"],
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
	QFont font = cfg.font;
	font.setPixelSize(qMax(4, qRound(font.pixelSize() * m.scale)));
	auto fontFor = [&](const ChatToken &t) {
		QFont f = font;
		f.setBold(t.bold || f.bold());
		f.setItalic(t.italic || f.italic());
		return f;
	};
	QFontMetrics fm(font);
	const int fh = fm.height(), eh = qRound(fh * cfg.emoteScale), space = fm.horizontalAdvance(' ');
	const int left = cfg.msgPad + cfg.accentWidth, inner = qMax(1, cfg.width - cfg.msgPad - left);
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
			it.h = t.badge ? qRound(fh * cfg.badgeScale) : eh;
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
			it.w = QFontMetrics(fontFor(t)).horizontalAdvance(t.text);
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
		lineY << lineY.last() + h + cfg.lineSpacing;
	const int contentW = cfg.fitWidth ? *std::max_element(lineW.begin(), lineW.end()) : inner;
	m.cache = QImage(contentW + left + cfg.msgPad, lineY.last() - cfg.lineSpacing + 2 * cfg.msgPad,
			 QImage::Format_ARGB32_Premultiplied);
	m.cache.fill(Qt::transparent);
	m.anims.clear();

	QPainter p(&m.cache);
	p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
	QColor bg = m.bg.isValid() ? m.bg : m.kind == ChatMessage::Normal ? cfg.msgBg : cfg.highlight;
	QPainterPath shape;
	shape.addRoundedRect(m.cache.rect(), cfg.radius, cfg.radius);
	p.fillPath(shape, bg);
	if (cfg.accentWidth > 0) {
		p.setClipPath(shape);
		p.fillRect(0, 0, cfg.accentWidth, m.cache.height(), m.accent);
		p.setClipping(false);
	}
	for (const Item &it : items) {
		int x = left + it.x + (contentW - lineW[it.line]) * cfg.align / 2;
		int y = cfg.msgPad + lineY[it.line] + (lineH[it.line] - it.h) / 2;
		if (it.img) {
			if (it.img->frames.size() > 1)
				m.anims << ChatMessage::Anim{QRect(x, y, it.w, it.h), it.img};
			else if (!it.img->frames.isEmpty())
				p.drawImage(QRect(x, y, it.w, it.h), it.img->frames[0]);
			continue;
		}
		QFont f = fontFor(*it.t);
		p.setFont(f);
		if (cfg.shadowOn) {
			p.setPen(cfg.shadow);
			p.drawText(x + 2, y + fm.ascent() + 2, it.t->text);
		}
		if (cfg.outlineOn && cfg.outlineSize > 0) {
			QPainterPath path;
			path.addText(x, y + fm.ascent(), f, it.t->text);
			p.strokePath(path, QPen(cfg.outline, cfg.outlineSize * 2.0, Qt::SolidLine, Qt::RoundCap,
						Qt::RoundJoin));
		}
		p.setPen(it.t->color);
		p.drawText(x, y + fm.ascent(), it.t->text);
	}
}

void ChatWorker::compose()
{
	const qint64 t = now(), fadeMs = cfg.fadeSec * 1000LL, animMs = qMax(1, cfg.animMs);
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
		animating |= (cfg.anim && t - m.born < animMs) || (fadeMs > 0 && t - m.born > fadeMs) ||
			     !m.anims.isEmpty();
	// Keep drawing one frame past the end of an animation so it settles fully opaque and in place
	if (!dirty && !animating && !animated)
		return;
	dirty = false;
	animated = animating;

	QImage canvas(qMax(1, cfg.width), qMax(1, cfg.height), QImage::Format_ARGB32_Premultiplied);
	canvas.fill(cfg.bg);
	QPainter p(&canvas);
	int y = cfg.newestTop ? 0 : cfg.height;
	for (auto it = msgs.rbegin(); it != msgs.rend() && (cfg.newestTop ? y < cfg.height : y > 0); ++it) {
		const qint64 age = t - it->born;
		const int h = it->cache.height();
		double a = 1.0, dx = 0.0;
		if (cfg.anim && age < animMs) {
			a = double(age) / animMs;
			dx = cfg.anim == 2 ? (1.0 - a) * (cfg.align == 2 ? 60 : -60) : 0.0;
		}
		if (fadeMs > 0 && age > fadeMs)
			a *= qMax(0.0, 1.0 - double(age - fadeMs) / animMs);
		const QPoint pos(qRound(dx) + (cfg.width - it->cache.width()) * cfg.align / 2,
				 cfg.newestTop ? y : y - h);
		y += cfg.newestTop ? h + cfg.spacing : -(h + cfg.spacing);
		p.setOpacity(a);
		p.drawImage(pos, it->cache);
		for (const auto &an : it->anims)
			p.drawImage(an.rect.topLeft() + pos, an.img->frame(t, an.rect.height()));
	}
	p.end();
	onFrame(canvas);
}
