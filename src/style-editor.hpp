#pragma once

#include <QImage>
#include <QJsonObject>
#include <QString>
#include <functional>

struct obs_source;
struct obs_data;

void openStyleEditor(obs_source *src, std::function<QImage()> grab); // grab: latest rendered frame
QString themesDir();
bool saveTheme(obs_data *settings);
bool importTheme();
void openThemesFolder();
void applyTheme(obs_data *settings, const QByteArray &json, bool reset);
QJsonObject settingsJson(obs_data *settings); // every value, defaults included
