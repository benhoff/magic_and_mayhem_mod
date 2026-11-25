#pragma once
#include <QString>

// Read-only presentation of an existing save. Never restores or rewrites it.
QString describeSavedGame(const QString& gameRoot,const QString& stem);
