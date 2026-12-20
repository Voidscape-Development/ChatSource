#pragma once

#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QRegularExpression>
#include <QStringList>
#include <deque>
#include <functional>
#include <memory>
#include <variant>

class QSslSocket;
class QNetworkAccessManager;
class QJsonDocument;
class QTimer;

// Every look property. Rules may override any of them except canvas ones (see STYLE_PROPS)
struct ChatStyle {
	QFont font, nameFont;
	QColor text, outline, shadow, name, namePill, bg, bg2, highlight, border, boxShadow, accent, canvas;
	bool bold{}, outlineOn{}, shadowOn{}, userColors{}, nameUpper{}, badges{}, timestamps{}, gradient{}, fitWidth{},
		hasNameFont{};
	int letterSpacing{}, scale{}, lineSpacing{}, outlineSize{}, shadowX{}, shadowY{}, shadowBlur{}, nameMinLight{},
		nameLayout{}, gradientAngle{}, borderWidth{}, radius{}, padding{}, margin{}, boxBlur{}, accentWidth{},
		accentSide{}, opacity{}, align{}, direction{}, spacing{}, edgeFade{}, anim{}, animMs{}, exitAnim{};
	double emoteScale{}, badgeScale{};
	QString nameSuffix, timeFormat;
	ChatStyle();
	void read(const QJsonObject &o); // applies only the keys present
};

using StyleMember = std::variant<QColor ChatStyle::*, QFont ChatStyle::*, QString ChatStyle::*, bool ChatStyle::*,
				 int ChatStyle::*, double ChatStyle::*>;
struct StyleProp {
	const char *key, *label, *group;
	StyleMember member;
	QJsonValue def; // null = optional, unset by default
	double min = 0, max = 0;
	const char *items = nullptr; // "|"-separated locale keys: an int member shown as a list
};
extern const QVector<StyleProp> STYLE_PROPS;
extern const char *CANVAS_GROUP;
QColor jsonColor(const QJsonValue &v); // OBS 0xAABBGGRR number or "#AARRGGBB"
QFont jsonFont(const QJsonValue &v);
QJsonValue obsColor(const QColor &c);

struct ChatRule {
	enum Match { Everyone, Badge, User, Keyword, Type, Regex } match = Everyone;
	QStringList values;
	QRegularExpression re;
	bool hide = false;
	QJsonObject style;
};
QVector<ChatRule> parseRules(const QString &json);

struct ChatConfig {
	QString channel;
	bool bttv = true, ffz = true, stv = true, hideCommands = true, alerts = true, replies = true, test = false;
	int width = 400, height = 600, maxMsgs = 50, fadeSec = 0, testMs = 2000;
	QStringList ignored;
	QVector<ChatRule> rules;
	ChatStyle style;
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
	bool bold = false, italic = false, zeroWidth = false, badge = false, name = false;
};

struct ChatMessage {
	enum Kind { Normal, Highlight, Alert } kind = Normal;
	QString id, userId, raw; // raw IRC line, kept to rebuild the message when the style changes
	QVector<ChatToken> tokens;
	qint64 born = 0;
	ChatStyle st; // base style plus matching rules
	QColor accent;
	QImage cache; // the box plus `ext` pixels on every side for its shadow
	int ext = 0, boxW = 0, boxH = 0;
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
	void addChat(const IrcMessage &m, bool alert, qint64 born = 0);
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
