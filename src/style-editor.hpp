#pragma once

#include <QString>

struct obs_source;
struct obs_data;

void openStyleEditor(obs_source *src);
QString themesDir();
bool saveTheme(obs_data *settings);
bool importTheme();
void openThemesFolder();
void applyTheme(obs_data *settings, const QByteArray &json, bool reset);
