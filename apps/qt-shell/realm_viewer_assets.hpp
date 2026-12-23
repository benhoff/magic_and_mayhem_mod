#pragma once
#include <QPoint>
#include <QString>
#include <QVector>
#include <array>
namespace mnm::ui {
struct RealmCatalogRegion {
    int artworkNumber=1;
    QString name;
    QPoint flagPosition;
    QPoint flagAnchor;
    std::array<QPoint,4> wizardSlots{};
};
struct RealmViewWizardMetadata {
    int wizardIndex=0;
    int iconIndex=0;
    int flagSequence=0;
    int startLocation=1;
};
struct RealmViewMetadata {
    int playerWizard=0;
    int lastRegion=0;
    QVector<RealmViewWizardMetadata> wizards;
    QVector<int> regionOwners;
};
struct RealmTutorialDialog {
    int id=0;
    int speechBoxNum=2;
    QString name;
    QString speech;
    QString face;
};
// Offline display metadata only. Does not infer campaign IDs or availability.
std::array<QVector<RealmCatalogRegion>,3> loadRealmCatalog(const QString& root);
// Optional installed Realms/{Celtic,Greek,Medieval}/RealmView.cfg display metadata.
std::array<RealmViewMetadata,3> loadRealmViewMetadata(const QString& root);
// Optional installed Interface/RealmViewer/realmviewtutorial.cfg dialogs (DIALOG_0..3).
QVector<RealmTutorialDialog> loadRealmTutorialDialogs(const QString& root);
}
