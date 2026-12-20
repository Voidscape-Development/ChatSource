#pragma once

#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QRegularExpression>
#include <QStringList>
#include <deque>
#include <functional>
#include <memory>

class QSslSocket;
class QNetworkAccessManager;
class QJsonDocument;
class QTimer;

// A style rule: messages matching it get its overrides; later rules win
struct ChatRule {
	enum Match { Everyone, Badge, User, Keyword, Type, Regex } match = Everyone;
	QStringList values;
	QRegularExpression re;
	QColor name, text, bg, accent; // invalid = unchanged
	bool bold = false, hide = false;
	int scale = 100;
};
QVector<ChatRule> parseRules(const QString &json);

struct ChatConfig {
	QString channel;
	QFont font;
	QColor text, bg, msgBg, outline, shadow, highlight;
	bool userColors = true, outlineOn = true, shadowOn = false, badges = true, bttv = true, ffz = true, stv = true,
	     hideCommands = true, alerts = true, replies = true, newestTop = false, test = false, stacked = false,
	     fitWidth = false, timestamps = false;
	int width = 400, height = 600, radius = 0, msgPad = 4, spacing = 4, outlineSize = 2, maxMsgs = 50, fadeSec = 0,
	    anim = 1, align = 0, animMs = 300, testMs = 2000, accentWidth = 0, lineSpacing = 0;
	double emoteScale = 1.5, badgeScale = 1.0;
	QStringList ignored;
	QString nameSuffix = ":", timeFormat = "HH:mm";
	QVector<ChatRule> rules;
};

struct ChatImage {
	QVector<QImage> frames, scaled;
	QVector<int> delays;
	int total = 0, scaledH = 0;
	const QImage &frame(qint64 ms, int h);
};

struct ChatToken {
	enum Type { Text, Image, Break } type = Text;
	QString text; // word, or image URL
	QColor color;
	bool bold = false, italic = false, zeroWidth = false, badge = false;
};

struct ChatMessage {
	enum Kind { Normal, Highlight, Alert } kind = Normal;
	QString id, userId;
	QVector<ChatToken> tokens;
	qint64 born = 0;
	QColor bg, accent; // per-message overrides from rules
	double scale = 1.0;
	QImage cache;
	struct Anim {
		QRect rect;
		std::shared_ptr<ChatImage> img;
	};
	QVector<Anim> anims;
};

struct IrcMessage;

class ChatWorker : public QObject {
public:
	using FrameFn = std::function<void(const QImage &)>;
	explicit ChatWorker(FrameFn fn) : onFrame(std::move(fn)) {}
	void apply(const ChatConfig &c); // must run on the worker thread

private:
	struct Emote {
		QString url;
		bool zeroWidth;
		int provider; // 0 BTTV, 1 FFZ, 2 7TV
	};

	void init();
	void openSocket();
	void handle(const QString &line);
	void addChat(const IrcMessage &m, bool alert);
	void addWords(QVector<ChatToken> &out, const QString &text, const QColor &c, bool bold, bool italic,
		      const QString &emotesTag = {}, const QString &skipWord = {});
	void fakeChat();
	void fetchChannel();
	void getJson(const QString &url, std::function<void(const QJsonDocument &)> cb);
	std::shared_ptr<ChatImage> image(const QString &url);
	void fetchImage(const QString &url, std::shared_ptr<ChatImage> img, int tries);
	const Emote *findEmote(const QString &word) const;
	QString badgeUrl(const QString &badge) const;
	void layout(ChatMessage &m);
	void compose();

	FrameFn onFrame;
	ChatConfig cfg;
	QSslSocket *sock = nullptr;
	QNetworkAccessManager *net = nullptr;
	QTimer *fake = nullptr;
	QByteArray buf;
	QString roomId;
	QHash<QString, QString> globalBadges, channelBadges, ffzBadges;
	QHash<QString, Emote> globalEmotes, channelEmotes;
	QHash<QString, std::shared_ptr<ChatImage>> images;
	std::deque<ChatMessage> msgs;
	bool dirty = true, relayout = false, animated = false;
};
