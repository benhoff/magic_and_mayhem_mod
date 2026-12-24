#pragma once
#include <QImage>
#include <QMetaType>
#include <QWidget>
#include <array>
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QRadioButton;
class QSlider;
class PreferencesWidget final : public QWidget {
    Q_OBJECT
public:
    enum class Resolution { High, Low };
    Q_ENUM(Resolution)
    enum class Animation { Full, Cut };
    Q_ENUM(Animation)
    enum class Speed { Fast, Medium, Slow };
    Q_ENUM(Speed)
    enum class Scaling { Sharp, Smooth, Integer };
    Q_ENUM(Scaling)
    struct NativeOptions {
        Scaling scaling = Scaling::Sharp;
        bool fullscreen = false;
        int difficulty = 0; // 0=Initiate, 1=Apprentice, 2=Adept, 3=Wizard
        int uiLevel = 0;        // -5000..0 hundredths dB offset for AudioChannel::ui
        int spellsLevel = 0;    // -5000..0 hundredths dB offset for AudioChannel::spells
        int creaturesLevel = 0; // -5000..0 hundredths dB offset for AudioChannel::creatures
        int ambientLevel = 0;   // -5000..0 hundredths dB offset for AudioChannel::ambient
        int frameRateLimit = 0; // 0 = VSync (display refresh), 30 / 60 / 120 = user FPS cap
        bool edgeScrolling = true;
        bool showPerformanceHud = false;
        bool sp1Balance = false; // Opt-in official UK SP1 (v1.1) spell/creature/Greek WZD balance
        bool operator==(const NativeOptions& other) const {
            return scaling==other.scaling && fullscreen==other.fullscreen && difficulty==other.difficulty &&
                uiLevel==other.uiLevel && spellsLevel==other.spellsLevel &&
                creaturesLevel==other.creaturesLevel && ambientLevel==other.ambientLevel &&
                frameRateLimit==other.frameRateLimit && edgeScrolling==other.edgeScrolling &&
                showPerformanceHud==other.showPerformanceHud && sp1Balance==other.sp1Balance;
        }
    };
    struct Settings {
        int musicLevel = -1500;
        int soundLevel = -1000;
        Resolution resolution = Resolution::High;
        Animation animation = Animation::Full;
        Speed dialogueSpeed = Speed::Medium;
        Speed gameSpeed = Speed::Medium;
        bool borderPicture = true;
        bool operator==(const Settings& other) const {
            return musicLevel==other.musicLevel && soundLevel==other.soundLevel && resolution==other.resolution &&
                animation==other.animation && dialogueSpeed==other.dialogueSpeed && gameSpeed==other.gameSpeed && borderPicture==other.borderPicture;
        }
    };
    struct ControlPolicy {
        std::array<int,2> minimum{0,-2500},maximum{15,0},step{1,50};
        std::array<bool,12> radios{};std::array<bool,2> sliders{};
        bool canApply=false,canCancel=false;
    };
    bool setEngineSettings(const Settings&,const ControlPolicy&,QString* error=nullptr);
    void setControlAvailability(const ControlPolicy&);
    explicit PreferencesWidget(QWidget* parent = nullptr);
    bool loadAssets(const QString& root, QString* error = nullptr);
    bool setSettings(const Settings& settings, QString* error = nullptr);
    Settings settings() const { return accepted_; }
    Settings draftSettings() const;
    QRect contentRect() const;
    void focusFirstControl();
    void setCreatureTitlesVisible(bool enabled);
    bool creatureTitlesVisible() const { return acceptedCreatureTitles_; }
    void setNativeOptionsVisible(bool visible);
    bool nativeOptionsVisible() const { return nativeOptionsVisible_; }
    void setNativeOptions(const NativeOptions& options);
    NativeOptions nativeOptions() const { return acceptedNative_; }
    NativeOptions draftNativeOptions() const;
Q_SIGNALS:
    void settingsApplied(const PreferencesWidget::Settings& settings);
    void cancelled();
    void audioLevelChanged(int channel,int value);
    void channelLevelChanged(int channel,int value);
    void creatureTitlesApplied(bool enabled);
    void nativeOptionsApplied(const PreferencesWidget::NativeOptions& options);
protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
private:
    bool validSettings(const Settings& settings, const std::array<int,2>& minimum, const std::array<int,2>& maximum) const;
    void populate(const Settings& settings);
    void apply();
    void cancel();
    void arrange();
    Settings accepted_;
    NativeOptions acceptedNative_;
    QCheckBox* creatureTitles_=nullptr;
    QCheckBox* fullscreen_=nullptr;
    QLabel* scalingLabel_=nullptr;
    QComboBox* scaling_=nullptr;
    QLabel* difficultyLabel_=nullptr;
    QComboBox* difficulty_=nullptr;
    QLabel* frameRateLabel_=nullptr;
    QComboBox* frameRate_=nullptr;
    QCheckBox* edgeScrolling_=nullptr;
    QCheckBox* showPerformanceHud_=nullptr;
    QCheckBox* sp1Balance_=nullptr;
    std::array<QLabel*,4> channelLabels_{};
    std::array<QSlider*,4> channelSliders_{};
    bool acceptedCreatureTitles_=true;
    bool nativeOptionsVisible_=false;
    bool populating_=false,engineMode_=false;
    QImage background_;
    std::array<QLabel*,11> labels_{};
    std::array<QRect,11> labelRectangles_{};
    std::array<QRadioButton*,12> radios_{};
    std::array<QRect,12> radioRectangles_{};
    std::array<QButtonGroup*,5> groups_{};
    std::array<QSlider*,2> sliders_{};
    std::array<QRect,2> sliderRectangles_{};
    std::array<int,2> minimum_{-5000,-5000},maximum_{0,0};
    QPushButton* ok_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QRect okRectangle_,cancelRectangle_;
};
Q_DECLARE_METATYPE(PreferencesWidget::Settings)
Q_DECLARE_METATYPE(PreferencesWidget::NativeOptions)
