#include "preferences_widget.hpp"
#include "menu_assets.hpp"
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <algorithm>
#include <stdexcept>
namespace {
int alignment(const QString& value) {
    if (value=="LEFT") return Qt::AlignLeft | Qt::AlignVCenter;
    if (value=="CENTRE") return Qt::AlignCenter;
    throw std::runtime_error("Invalid Preferences text alignment");
}
int number(const QString& value) {
    bool ok=false; const int result=value.toInt(&ok);
    if (!ok || result < -100000 || result > 100000) throw std::runtime_error("Invalid Preferences slider bound");
    return result;
}
}
PreferencesWidget::PreferencesWidget(QWidget* parent) : QWidget(parent) {
    resize(800,600); setMinimumSize(320,240); setWindowTitle("Magic & Mayhem — Preferences preview");
    for (int i=0;i<11;++i) {
        labels_[i]=new QLabel(this); labels_[i]->setObjectName(QString("preferencesText%1").arg(i+1));
        labels_[i]->setTextFormat(Qt::PlainText); labels_[i]->setStyleSheet("color: #3e2313; background: transparent;");
    }
    for (auto& group:groups_) group=new QButtonGroup(this);
    for (int i=0;i<12;++i) {
        radios_[i]=new QRadioButton(this); radios_[i]->setObjectName(QString("preferencesRadio%1").arg(i+1));
        radios_[i]->setStyleSheet(
            "QRadioButton { color: #2b170b; background: transparent; spacing: 6px; }"
            "QRadioButton::indicator { width: 14px; height: 14px; border: 2px solid #594426; border-radius: 8px; background: #14100b; }"
            "QRadioButton::indicator:checked { background: qradialgradient(cx:0.45, cy:0.45, radius:0.55,"
            " stop:0 #f5e6c4, stop:0.42 #c8b080, stop:0.55 #1d150e, stop:1 #0d0906); border: 2px solid #8a6c3a; }");
        const int group=i<2?0:i<4?1:i<7?2:i<10?3:4;
        const int first=group==0?0:group==1?2:group==2?4:group==3?7:10;
        groups_[group]->addButton(radios_[i],i-first); radios_[i]->installEventFilter(this);
    }
    for (int i=0;i<2;++i) {
        sliders_[i]=new QSlider(Qt::Horizontal,this); sliders_[i]->setObjectName(QString("preferencesSlider%1").arg(i+1));
        sliders_[i]->setRange(minimum_[i],maximum_[i]); sliders_[i]->setSingleStep(100); sliders_[i]->setPageStep(500);
        connect(sliders_[i],&QSlider::valueChanged,this,[this,i](int value){if(!populating_)emit audioLevelChanged(i,value);});
        sliders_[i]->setAccessibleName(i==0?"Music level":"Sound effects level"); sliders_[i]->installEventFilter(this);
        sliders_[i]->setStyleSheet(mnm::ui::menuSliderStyle());
    }
    ok_=new QPushButton("OK",this); ok_->setObjectName("preferencesOk");
    cancel_=new QPushButton("Cancel",this); cancel_->setObjectName("preferencesCancel");
    const char* checkStyle =
        "QCheckBox { color: #2b170b; background: transparent; spacing: 6px; }"
        "QCheckBox::indicator { width: 13px; height: 13px; border: 2px solid #594426; border-radius: 3px; background: #dfd0ae; }"
        "QCheckBox::indicator:hover { border-color: #8a6c3a; background: #efe2c4; }"
        "QCheckBox::indicator:checked { background: qradialgradient(cx:0.45, cy:0.45, radius:0.65,"
        " stop:0 #f5e6c4, stop:0.55 #c8a258, stop:0.75 #3e2313, stop:1 #24130a); border: 2px solid #594426; }"
        "QCheckBox::indicator:disabled { border-color: #8c7b60; background: #cbbd9f; }";
    creatureTitles_=new QCheckBox("Show creature titles",this);
    creatureTitles_->setObjectName("showCreatureTitles");
    creatureTitles_->setToolTip("Show a small creature-type label after hovering for one second.");
    creatureTitles_->setStyleSheet(checkStyle);
    creatureTitles_->installEventFilter(this);
    const char* comboStyle =
        "QComboBox { color: #3e2313; background: #dfd0ae; border: 1px solid #ac915a; padding: 1px 6px; }"
        "QComboBox QAbstractItemView { color: #3e2313; background: #e8d9b8; selection-color: #fff5d6; selection-background-color: #302719; }";
    fullscreen_=new QCheckBox("Fullscreen",this);
    fullscreen_->setObjectName("preferencesFullscreen");
    fullscreen_->setToolTip("Toggle fullscreen presentation for the pure-native campaign window.");
    fullscreen_->setStyleSheet(checkStyle);
    fullscreen_->installEventFilter(this);
    fullscreen_->hide();
    scalingLabel_=new QLabel("Scaling",this);
    scalingLabel_->setObjectName("preferencesScalingLabel");
    scalingLabel_->setStyleSheet("color: #3e2313; background: transparent;");
    scalingLabel_->hide();
    scaling_=new QComboBox(this);
    scaling_->setObjectName("preferencesScaling");
    scaling_->addItems({"Sharp","Smooth","Integer"});
    scaling_->setStyleSheet(comboStyle);
    scaling_->installEventFilter(this);
    scaling_->hide();
    difficultyLabel_=new QLabel("Difficulty",this);
    difficultyLabel_->setObjectName("preferencesDifficultyLabel");
    difficultyLabel_->setStyleSheet("color: #3e2313; background: transparent;");
    difficultyLabel_->hide();
    difficulty_=new QComboBox(this);
    difficulty_->setObjectName("preferencesDifficulty");
    difficulty_->addItems({"Initiate","Apprentice","Adept","Wizard"});
    difficulty_->setStyleSheet(comboStyle);
    difficulty_->installEventFilter(this);
    difficulty_->hide();
    frameRateLabel_=new QLabel("FPS",this);
    frameRateLabel_->setObjectName("preferencesFrameRateLabel");
    frameRateLabel_->setStyleSheet("color: #3e2313; background: transparent;");
    frameRateLabel_->hide();
    frameRate_=new QComboBox(this);
    frameRate_->setObjectName("preferencesFrameRate");
    frameRate_->addItem("VSync",0);
    frameRate_->addItem("30 FPS",30);
    frameRate_->addItem("60 FPS",60);
    frameRate_->addItem("120 FPS",120);
    frameRate_->setStyleSheet(comboStyle);
    frameRate_->setToolTip("Display presentation cap (simulation always runs at authentic 20 Hz).");
    frameRate_->installEventFilter(this);
    frameRate_->hide();
    edgeScrolling_=new QCheckBox("Edge-scroll camera",this);
    edgeScrolling_->setObjectName("preferencesEdgeScrolling");
    edgeScrolling_->setToolTip("Scroll the battlefield camera smoothly when the cursor reaches viewport edges.");
    edgeScrolling_->setStyleSheet(checkStyle);
    edgeScrolling_->installEventFilter(this);
    edgeScrolling_->hide();
    showPerformanceHud_=new QCheckBox("FPS / Frame HUD (F3)",this);
    showPerformanceHud_->setObjectName("preferencesPerformanceHud");
    showPerformanceHud_->setToolTip("Display a lightweight live FPS, frame-time, and 20 Hz simulation tick badge in battle.");
    showPerformanceHud_->setStyleSheet(checkStyle);
    showPerformanceHud_->installEventFilter(this);
    showPerformanceHud_->hide();
    sp1Balance_=new QCheckBox("SP1 (v1.1) Balance",this);
    sp1Balance_->setObjectName("preferencesSp1Balance");
    sp1Balance_->setToolTip("Apply official UK Service Pack 1 (v1.1) spell, creature, and Greek wizard balance tuning to new battles and Grimoire stats.");
    sp1Balance_->setStyleSheet(checkStyle);
    sp1Balance_->installEventFilter(this);
    sp1Balance_->hide();
    static constexpr const char* kChannelTitles[4]={"UI","Spells","Creatures","Ambient"};
    static constexpr const char* kChannelLabelNames[4]={
        "preferencesUiLabel","preferencesSpellsLabel","preferencesCreaturesLabel","preferencesAmbientLabel"};
    static constexpr const char* kChannelSliderNames[4]={
        "preferencesUiSlider","preferencesSpellsSlider","preferencesCreaturesSlider","preferencesAmbientSlider"};
    const QString sliderStyle = mnm::ui::menuSliderStyle();
    for (int i=0;i<4;++i) {
        channelLabels_[i]=new QLabel(kChannelTitles[i],this);
        channelLabels_[i]->setObjectName(kChannelLabelNames[i]);
        channelLabels_[i]->setStyleSheet("color: #3e2313; background: transparent;");
        channelLabels_[i]->hide();
        channelSliders_[i]=new QSlider(Qt::Horizontal,this);
        channelSliders_[i]->setObjectName(kChannelSliderNames[i]);
        channelSliders_[i]->setRange(-5000,0);
        channelSliders_[i]->setSingleStep(100);
        channelSliders_[i]->setPageStep(500);
        channelSliders_[i]->setValue(0);
        channelSliders_[i]->setAccessibleName(QString("%1 volume").arg(kChannelTitles[i]));
        channelSliders_[i]->setToolTip(QString("Per-channel %1 volume attenuation (-5000 = silent, 0 = full).").arg(kChannelTitles[i]));
        channelSliders_[i]->setStyleSheet(sliderStyle);
        channelSliders_[i]->installEventFilter(this);
        channelSliders_[i]->hide();
        connect(channelSliders_[i],&QSlider::valueChanged,this,[this,i](int value){if(!populating_)emit channelLevelChanged(i,value);});
    }
    for (auto* button:{ok_,cancel_}) { button->setStyleSheet(mnm::ui::menuButtonStyle()); button->setCursor(Qt::PointingHandCursor); button->installEventFilter(this); }
    connect(ok_,&QPushButton::clicked,this,&PreferencesWidget::apply);
    connect(cancel_,&QPushButton::clicked,this,&PreferencesWidget::cancel);
    QWidget::setTabOrder(sliders_[0],sliders_[1]); QWidget::setTabOrder(sliders_[1],radios_[0]);
    for (int i=0;i<11;++i) QWidget::setTabOrder(radios_[i],radios_[i+1]);
    QWidget::setTabOrder(radios_[11],creatureTitles_); QWidget::setTabOrder(creatureTitles_,fullscreen_);
    QWidget::setTabOrder(fullscreen_,scaling_); QWidget::setTabOrder(scaling_,difficulty_);
    QWidget::setTabOrder(difficulty_,frameRate_); QWidget::setTabOrder(frameRate_,channelSliders_[3]); QWidget::setTabOrder(channelSliders_[3],channelSliders_[1]);
    QWidget::setTabOrder(channelSliders_[1],channelSliders_[2]); QWidget::setTabOrder(channelSliders_[2],channelSliders_[0]);
    QWidget::setTabOrder(channelSliders_[0],edgeScrolling_); QWidget::setTabOrder(edgeScrolling_,showPerformanceHud_);
    QWidget::setTabOrder(showPerformanceHud_,sp1Balance_); QWidget::setTabOrder(sp1Balance_,ok_); QWidget::setTabOrder(ok_,cancel_);
    populate(accepted_);
}
bool PreferencesWidget::loadAssets(const QString& root, QString* error) {
    if (error) error->clear();
    try {
        const auto assets=mnm::ui::loadMenuAssets(root,"Interface/BattleOptionsScreen","screen (Battle Options).cfg");
        std::array<QRect,11> labels; std::array<QString,11> texts; std::array<int,11> alignments;
        std::array<QRect,12> radios; std::array<QString,12> choices;
        std::array<QRect,2> sliders; std::array<int,2> minimum,maximum;
        for (int i=0;i<11;++i) {
            const auto entry=assets.layout.value(QString("TEXT_%1").arg(i+1));
            labels[i]=mnm::ui::rectangle(entry.value("Rect2")); alignments[i]=alignment(entry.value("TextFlags"));
            if (entry.value("Font")!=(i==0?"LARGE":"SMALL")) throw std::runtime_error("Invalid Preferences heading font");
            if (!entry.value("Text").isEmpty()) texts[i]=mnm::ui::textLabel(assets.strings,entry.value("Text"));
        }
        for (int i=0;i<12;++i) {
            const auto entry=assets.layout.value(QString("RADIOBUTTON_%1").arg(i+1));
            radios[i]=mnm::ui::rectangle(entry.value("Rect2")); choices[i]=mnm::ui::textLabel(assets.strings,entry.value("Text"));
            if (entry.value("Font")!="SMALL") throw std::runtime_error("Invalid Preferences radio font");
        }
        for (int i=0;i<2;++i) {
            const auto entry=assets.layout.value(QString("SLIDERBAR_%1").arg(i+1));
            sliders[i]=mnm::ui::rectangle(entry.value("Rect2")); minimum[i]=number(entry.value("minValue")); maximum[i]=number(entry.value("maxValue"));
            if (minimum[i]>=maximum[i]) throw std::runtime_error("Invalid Preferences slider range");
        }
        const auto ok=assets.layout.value("TEXTBUTTON_1"),cancel=assets.layout.value("TEXTBUTTON_2");
        const auto okRect=mnm::ui::rectangle(ok.value("Rect2")),cancelRect=mnm::ui::rectangle(cancel.value("Rect2"));
        const auto okText=mnm::ui::textLabel(assets.strings,ok.value("Text")),cancelText=mnm::ui::textLabel(assets.strings,cancel.value("Text"));
        if (ok.value("Font")!="LARGE" || cancel.value("Font")!="LARGE") throw std::runtime_error("Invalid Preferences button font");
        if(engineMode_){minimum=minimum_;maximum=maximum_;}
        const auto draft=draftSettings();const bool titlesDraft=creatureTitles_->isChecked();
        if (!validSettings(accepted_,minimum,maximum) || !validSettings(draft,minimum,maximum)) throw std::runtime_error("Preferences state outside configured slider range");
        mnm::ui::installMenuFonts(this,assets.fonts);
        background_=assets.background; labelRectangles_=labels; radioRectangles_=radios; sliderRectangles_=sliders; minimum_=minimum; maximum_=maximum;
        okRectangle_=okRect; cancelRectangle_=cancelRect; ok_->setText(okText); cancel_->setText(cancelText);
        for (int i=0;i<11;++i) { labels_[i]->setText(texts[i]); labels_[i]->setAlignment(Qt::Alignment(alignments[i])); labels_[i]->setVisible(!texts[i].isEmpty()); }
        for (int i=0;i<12;++i) radios_[i]->setText(choices[i]);
        populating_=true;for (int i=0;i<2;++i) sliders_[i]->setRange(minimum[i],maximum[i]);populating_=false;
        populate(draft);creatureTitles_->setChecked(titlesDraft); arrange(); update(); return true;
    } catch (const std::exception& failure) { if (error) *error=QString::fromUtf8(failure.what()); return false; }
}
bool PreferencesWidget::validSettings(const Settings& settings, const std::array<int,2>& minimum, const std::array<int,2>& maximum) const {
    return settings.musicLevel>=minimum[0] && settings.musicLevel<=maximum[0] && settings.soundLevel>=minimum[1] && settings.soundLevel<=maximum[1] &&
        int(settings.resolution)>=0 && int(settings.resolution)<=1 && int(settings.animation)>=0 && int(settings.animation)<=1 &&
        int(settings.dialogueSpeed)>=0 && int(settings.dialogueSpeed)<=2 && int(settings.gameSpeed)>=0 && int(settings.gameSpeed)<=2;
}
bool PreferencesWidget::setSettings(const Settings& settings, QString* error) {
    if (error) error->clear();
    if (!validSettings(settings,minimum_,maximum_)) { if (error) *error="Invalid Preferences snapshot."; return false; }
    accepted_=settings; populate(settings); return true;
}
bool PreferencesWidget::setEngineSettings(const Settings& settings,const ControlPolicy& policy,QString* error){
    if(error)error->clear();
    if(!validSettings(settings,policy.minimum,policy.maximum)||policy.minimum[0]>=policy.maximum[0]||policy.minimum[1]>=policy.maximum[1]||policy.step[0]<=0||policy.step[1]<=0){if(error)*error="Invalid live Preferences settings.";return false;}
    engineMode_=true;minimum_=policy.minimum;maximum_=policy.maximum;populating_=true;
    for(int i=0;i<2;++i){sliders_[i]->setRange(minimum_[i],maximum_[i]);sliders_[i]->setSingleStep(policy.step[i]);sliders_[i]->setPageStep(policy.step[i]*5);}
    populating_=false;accepted_=settings;populate(settings);setControlAvailability(policy);return true;
}
void PreferencesWidget::setControlAvailability(const ControlPolicy& policy){
    for(int i=0;i<12;++i)radios_[i]->setEnabled(policy.radios[i]);
    for(int i=0;i<2;++i)sliders_[i]->setEnabled(policy.sliders[i]);
    ok_->setEnabled(policy.canApply);cancel_->setEnabled(policy.canCancel);
    creatureTitles_->setEnabled(policy.canApply);
    fullscreen_->setEnabled(policy.canApply);
    scaling_->setEnabled(policy.canApply);
    difficulty_->setEnabled(policy.canApply);
    frameRate_->setEnabled(policy.canApply);
    edgeScrolling_->setEnabled(policy.canApply);
    showPerformanceHud_->setEnabled(policy.canApply);
    sp1Balance_->setEnabled(policy.canApply);
    for(int i=0;i<4;++i)channelSliders_[i]->setEnabled(policy.canApply && policy.sliders[1]);
}
void PreferencesWidget::setCreatureTitlesVisible(bool enabled){
    acceptedCreatureTitles_=enabled;creatureTitles_->setChecked(enabled);
}
void PreferencesWidget::setNativeOptionsVisible(bool visible){
    nativeOptionsVisible_=visible;
    fullscreen_->setVisible(visible);
    scalingLabel_->setVisible(visible);
    scaling_->setVisible(visible);
    difficultyLabel_->setVisible(visible);
    difficulty_->setVisible(visible);
    frameRateLabel_->setVisible(visible);
    frameRate_->setVisible(visible);
    edgeScrolling_->setVisible(visible);
    showPerformanceHud_->setVisible(visible);
    sp1Balance_->setVisible(visible);
    for(int i=0;i<4;++i){channelLabels_[i]->setVisible(visible);channelSliders_[i]->setVisible(visible);}
    arrange();
}
namespace {
int sanitizeFrameRateLimit(int value) {
    if (value == 30 || value == 60 || value == 120)
        return value;
    return 0; // VSync (display refresh)
}
int frameRateComboIndex(int limit) {
    switch (sanitizeFrameRateLimit(limit)) {
    case 30: return 1;
    case 60: return 2;
    case 120: return 3;
    default: return 0;
    }
}
} // namespace
void PreferencesWidget::setNativeOptions(const NativeOptions& options){
    acceptedNative_.scaling=options.scaling;
    acceptedNative_.fullscreen=options.fullscreen;
    acceptedNative_.difficulty=std::clamp(options.difficulty,0,3);
    acceptedNative_.uiLevel=std::clamp(options.uiLevel,-5000,0);
    acceptedNative_.spellsLevel=std::clamp(options.spellsLevel,-5000,0);
    acceptedNative_.creaturesLevel=std::clamp(options.creaturesLevel,-5000,0);
    acceptedNative_.ambientLevel=std::clamp(options.ambientLevel,-5000,0);
    acceptedNative_.frameRateLimit=sanitizeFrameRateLimit(options.frameRateLimit);
    acceptedNative_.edgeScrolling=options.edgeScrolling;
    acceptedNative_.showPerformanceHud=options.showPerformanceHud;
    acceptedNative_.sp1Balance=options.sp1Balance;
    populating_=true;
    fullscreen_->setChecked(acceptedNative_.fullscreen);
    scaling_->setCurrentIndex(std::clamp(int(acceptedNative_.scaling),0,2));
    difficulty_->setCurrentIndex(acceptedNative_.difficulty);
    frameRate_->setCurrentIndex(frameRateComboIndex(acceptedNative_.frameRateLimit));
    edgeScrolling_->setChecked(acceptedNative_.edgeScrolling);
    showPerformanceHud_->setChecked(acceptedNative_.showPerformanceHud);
    sp1Balance_->setChecked(acceptedNative_.sp1Balance);
    channelSliders_[0]->setValue(acceptedNative_.uiLevel);
    channelSliders_[1]->setValue(acceptedNative_.spellsLevel);
    channelSliders_[2]->setValue(acceptedNative_.creaturesLevel);
    channelSliders_[3]->setValue(acceptedNative_.ambientLevel);
    populating_=false;
}
PreferencesWidget::NativeOptions PreferencesWidget::draftNativeOptions() const {
    NativeOptions opts;
    opts.scaling=Scaling(std::clamp(scaling_->currentIndex(),0,2));
    opts.fullscreen=fullscreen_->isChecked();
    opts.difficulty=std::clamp(difficulty_->currentIndex(),0,3);
    opts.uiLevel=std::clamp(channelSliders_[0]->value(),-5000,0);
    opts.spellsLevel=std::clamp(channelSliders_[1]->value(),-5000,0);
    opts.creaturesLevel=std::clamp(channelSliders_[2]->value(),-5000,0);
    opts.ambientLevel=std::clamp(channelSliders_[3]->value(),-5000,0);
    opts.frameRateLimit=sanitizeFrameRateLimit(frameRate_->currentData().toInt());
    opts.edgeScrolling=edgeScrolling_->isChecked();
    opts.showPerformanceHud=showPerformanceHud_->isChecked();
    opts.sp1Balance=sp1Balance_->isChecked();
    return opts;
}
void PreferencesWidget::populate(const Settings& settings) {
    populating_=true;
    sliders_[0]->setValue(settings.musicLevel); sliders_[1]->setValue(settings.soundLevel);
    groups_[0]->button(int(settings.resolution))->setChecked(true); groups_[1]->button(int(settings.animation))->setChecked(true);
    groups_[2]->button(int(settings.dialogueSpeed))->setChecked(true); groups_[3]->button(int(settings.gameSpeed))->setChecked(true);
    groups_[4]->button(settings.borderPicture?0:1)->setChecked(true);
    creatureTitles_->setChecked(acceptedCreatureTitles_);
    fullscreen_->setChecked(acceptedNative_.fullscreen);
    scaling_->setCurrentIndex(std::clamp(int(acceptedNative_.scaling),0,2));
    difficulty_->setCurrentIndex(std::clamp(acceptedNative_.difficulty,0,3));
    frameRate_->setCurrentIndex(frameRateComboIndex(acceptedNative_.frameRateLimit));
    edgeScrolling_->setChecked(acceptedNative_.edgeScrolling);
    showPerformanceHud_->setChecked(acceptedNative_.showPerformanceHud);
    sp1Balance_->setChecked(acceptedNative_.sp1Balance);
    channelSliders_[0]->setValue(std::clamp(acceptedNative_.uiLevel,-5000,0));
    channelSliders_[1]->setValue(std::clamp(acceptedNative_.spellsLevel,-5000,0));
    channelSliders_[2]->setValue(std::clamp(acceptedNative_.creaturesLevel,-5000,0));
    channelSliders_[3]->setValue(std::clamp(acceptedNative_.ambientLevel,-5000,0));
    populating_=false;
}
PreferencesWidget::Settings PreferencesWidget::draftSettings() const {
    Settings settings; settings.musicLevel=sliders_[0]->value(); settings.soundLevel=sliders_[1]->value();
    settings.resolution=Resolution(groups_[0]->checkedId()); settings.animation=Animation(groups_[1]->checkedId());
    settings.dialogueSpeed=Speed(groups_[2]->checkedId()); settings.gameSpeed=Speed(groups_[3]->checkedId()); settings.borderPicture=groups_[4]->checkedId()==0;
    return settings;
}
void PreferencesWidget::apply() {
    if(!ok_->isEnabled())return;
    accepted_=draftSettings();acceptedCreatureTitles_=creatureTitles_->isChecked();
    acceptedNative_=draftNativeOptions();
    emit creatureTitlesApplied(acceptedCreatureTitles_);
    if(nativeOptionsVisible_)emit nativeOptionsApplied(acceptedNative_);
    emit settingsApplied(accepted_);
}
void PreferencesWidget::cancel() { if(!cancel_->isEnabled())return;populate(accepted_); emit cancelled(); }
void PreferencesWidget::focusFirstControl() {
    for(auto* slider:sliders_)if(slider->isEnabled()){slider->setFocus(Qt::OtherFocusReason);return;}
    for(auto* radio:radios_)if(radio->isEnabled()){radio->setFocus(Qt::OtherFocusReason);return;}
    (ok_->isEnabled()?ok_:cancel_)->setFocus(Qt::OtherFocusReason);
}
QRect PreferencesWidget::contentRect() const { return mnm::ui::menuContentRect(size()); }
void PreferencesWidget::arrange() {
    const auto canvas=contentRect(); const double scale=canvas.width()/800.0;
    auto map=[&](const QRect& r){return QRect(canvas.x()+qRound(r.x()*scale),canvas.y()+qRound(r.y()*scale),qRound(r.width()*scale),qRound(r.height()*scale));};
    auto font=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Body,scale);
    for (int i=0;i<11;++i) { labels_[i]->setGeometry(map(labelRectangles_[i])); labels_[i]->setFont(font); }
    for (int i=0;i<12;++i) { radios_[i]->setGeometry(map(radioRectangles_[i])); radios_[i]->setFont(font); }
    if (nativeOptionsVisible_) {
        // Place native options cleanly in the free parchment band (y=444..528) above OK/Cancel
        // (y=530..570), keeping Row 1 well left of Dialogue Scrolling (x<445 vs Slow at x=494)
        // so zero interactive controls overlap, crowd, or clip labels at 640x480..1920x1080.
        auto compactFont=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Body,scale*0.76);
        auto comboFont=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Body,scale*0.74);
        creatureTitles_->setGeometry(map(QRect(50,444,192,20))); creatureTitles_->setFont(compactFont);
        edgeScrolling_->setGeometry(map(QRect(256,444,180,20))); edgeScrolling_->setFont(compactFont);

        scalingLabel_->setGeometry(map(QRect(50,468,60,20))); scalingLabel_->setFont(compactFont);
        scaling_->setGeometry(map(QRect(112,468,84,20))); scaling_->setFont(comboFont);
        difficultyLabel_->setGeometry(map(QRect(204,468,74,20))); difficultyLabel_->setFont(compactFont);
        difficulty_->setGeometry(map(QRect(280,468,98,20))); difficulty_->setFont(comboFont);
        frameRateLabel_->setGeometry(map(QRect(386,468,34,20))); frameRateLabel_->setFont(compactFont);
        frameRate_->setGeometry(map(QRect(422,468,86,20))); frameRate_->setFont(comboFont);
        sp1Balance_->setGeometry(map(QRect(516,468,234,20))); sp1Balance_->setFont(compactFont);

        channelLabels_[3]->setGeometry(map(QRect(50,491,68,16))); channelLabels_[3]->setFont(compactFont);
        channelSliders_[3]->setGeometry(map(QRect(120,491,100,16)));
        channelLabels_[1]->setGeometry(map(QRect(228,491,54,16))); channelLabels_[1]->setFont(compactFont);
        channelSliders_[1]->setGeometry(map(QRect(284,491,100,16)));
        channelLabels_[2]->setGeometry(map(QRect(392,491,78,16))); channelLabels_[2]->setFont(compactFont);
        channelSliders_[2]->setGeometry(map(QRect(472,491,100,16)));
        channelLabels_[0]->setGeometry(map(QRect(580,491,24,16))); channelLabels_[0]->setFont(compactFont);
        channelSliders_[0]->setGeometry(map(QRect(606,491,144,16)));

        fullscreen_->setGeometry(map(QRect(128,510,126,18))); fullscreen_->setFont(compactFont);
        showPerformanceHud_->setGeometry(map(QRect(290,510,234,18))); showPerformanceHud_->setFont(compactFont);
    } else {
        creatureTitles_->setGeometry(map(QRect(100,475,360,30))); creatureTitles_->setFont(font);
    }
    for (int i=0;i<2;++i) sliders_[i]->setGeometry(map(sliderRectangles_[i]));
    font=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Heading,scale); labels_[0]->setFont(font); ok_->setFont(font); cancel_->setFont(font);
    ok_->setGeometry(map(okRectangle_)); cancel_->setGeometry(map(cancelRectangle_));
}
void PreferencesWidget::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); arrange(); }
bool PreferencesWidget::eventFilter(QObject* watched, QEvent* event) {
    if (event->type()==QEvent::KeyPress) {
        auto* key=static_cast<QKeyEvent*>(event);
        if (key->key()==Qt::Key_Escape || key->key()==Qt::Key_Return || key->key()==Qt::Key_Enter) {
            key->accept(); if (!key->isAutoRepeat()) { if (key->key()==Qt::Key_Escape || watched==cancel_) cancel(); else apply(); } return true;
        }
    }
    return QWidget::eventFilter(watched,event);
}
void PreferencesWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key()==Qt::Key_Escape || event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) {
        event->accept(); if (!event->isAutoRepeat()) { if (event->key()==Qt::Key_Escape) cancel(); else apply(); } return;
    }
    QWidget::keyPressEvent(event);
}
void PreferencesWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this); painter.fillRect(rect(),Qt::black);
    if (background_.isNull()) painter.fillRect(contentRect(),QColor("#b39a6a"));
    else { painter.setRenderHint(QPainter::SmoothPixmapTransform); painter.drawImage(contentRect(),background_); }
}
