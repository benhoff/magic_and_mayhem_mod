#pragma once
#include <QDialog>
#include <memory>
#include <functional>
class PerformanceStore;
class QTreeWidget;
class QPlainTextEdit;
class QLineEdit;
class QComboBox;
class QLabel;
class PerformanceTimeline;

class PerformanceWindow final:public QDialog {
public:
    explicit PerformanceWindow(QString database,QWidget* parent=nullptr);
    ~PerformanceWindow() override;
private:
    void refresh();
    void selectProblem();
    void selectIncident();
    void selectSession();
    void saveProblem();
    void moveIncident();
    void mergeProblem();
    void compare(bool save);
    void attempt(const std::function<void()>& action);
    QString database_;
    std::unique_ptr<PerformanceStore> store_;
    QTreeWidget *problems_=nullptr,*incidents_=nullptr,*sessions_=nullptr,*comparison_=nullptr,*comparisonHistory_=nullptr;
    QPlainTextEdit* comparisonDetails_=nullptr;
    QPlainTextEdit* deliveryDetails_=nullptr;
    QPlainTextEdit* worldDetails_=nullptr;
    QPlainTextEdit *metadata_=nullptr,*notes_=nullptr,*sessionDetails_=nullptr,*comparisonNotes_=nullptr;
    QLineEdit *label_=nullptr,*scenario_=nullptr;
    QComboBox *status_=nullptr,*baseline_=nullptr,*candidate_=nullptr;
    QLabel *message_=nullptr,*incidentInfo_=nullptr,*comparisonInfo_=nullptr;
    PerformanceTimeline* timeline_=nullptr;
};
