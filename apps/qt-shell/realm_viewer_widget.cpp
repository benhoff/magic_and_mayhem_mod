#include "realm_viewer_widget.hpp"
#include "live_hud_assets.hpp"
#include "menu_assets.hpp"
#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QShowEvent>
#include <QHideEvent>
#include <QLabel>
#include <QPainter>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace {
bool line(const QString& text,int limit){if(text.trimmed().isEmpty()||text.size()>limit)return false;for(const auto c:text)if(c.unicode()<32||c.unicode()==127)return false;return true;}
bool failure(QString* error,const QString& text){if(error)*error=text;return false;}
std::array<mnm::ui::MenuSpriteFrame,3> pair(const mnm::ui::MenuSpriteSheet& frames,int first){if(first<0||first+1>=frames.size()||frames[first].image.isNull()||frames[first+1].image.isNull())throw std::runtime_error("Missing Realm Viewer button pair");return {frames[first],frames[first+1],frames[first+1]};}
QSize spriteCanvasSize(const std::array<mnm::ui::MenuSpriteFrame,3>& frames,const QSize& fallback){
    if(frames[0].image.isNull())return fallback;
    const QSize sz=frames[0].image.size();
    return (sz.width()>0&&sz.height()>0)?sz:fallback;
}
constexpr int kTravelPointsPerTick=8;
const char* kLegacyButtonStyle=
    "QPushButton {color:#fff5d6;background:rgba(20,20,20,175);border:1px solid #ac915a;} "
    "QPushButton:checked,QPushButton:hover,QPushButton:focus {background:#51402a;} "
    "QPushButton:disabled {color:#888;}";
const char* kAuthenticRealmTabStyle=
    "QPushButton {color:#f3e2bc;background:rgba(24,18,12,210);border:1px solid #9d7f46;border-radius:3px;padding:1px 4px;} "
    "QPushButton:checked {color:#fff8e0;background:rgba(104,74,30,235);border:1px solid #e6c274;} "
    "QPushButton:hover {background:rgba(76,54,24,225);border:1px solid #d4af62;} "
    "QPushButton:focus {border:1px solid #fff0b8;} "
    "QPushButton:disabled {color:#7a6f5e;background:rgba(20,16,12,140);border:1px solid #4e4230;}";
const char* kAuthenticActionStyle=
    "QPushButton {color:#fff2cf;background:rgba(32,22,12,220);border:1px solid #c6a159;border-radius:3px;padding:2px 6px;} "
    "QPushButton:hover,QPushButton:focus {background:rgba(92,64,26,235);border:1px solid #f0ce7c;} "
    "QPushButton:disabled {color:#7e7464;background:rgba(22,18,14,150);border:1px solid #524634;}";
const char* kAuthenticHeadingStyle=
    "color:#fff4d4;background:rgba(24,17,10,215);border:1px solid #b5924d;border-radius:3px;padding:0px 8px;";
const char* kAuthenticHitButtonStyle=
    "QPushButton, QPushButton:focus, QPushButton:hover, QPushButton:pressed "
    "{background:transparent;border:none;color:transparent;outline:none;}";
}
RealmViewerWidget::RealmViewerWidget(QWidget* parent):QWidget(parent) {
    setMouseTracking(true);animationTimer_=new QTimer(this);animationTimer_->setObjectName("realmViewerAnimationTimer");animationTimer_->setInterval(40);connect(animationTimer_,&QTimer::timeout,this,&RealmViewerWidget::advanceAnimation);
    resize(800,600);setMinimumSize(320,240);setWindowTitle("Magic & Mayhem — Realm Viewer preview");
    auto button=[this](const QString& object,const QString& text){auto* b=new mnm::ui::SpriteButton(text,this);b->setObjectName(object);b->installEventFilter(this);b->setCursor(Qt::PointingHandCursor);b->setStyleSheet(kLegacyButtonStyle);return b;};
    const std::array<QString,3> names{"Celtic","Greek","Medieval"};for(int r=0;r<3;++r){realms_[r]=button(QString("realmViewerRealm%1").arg(r),names[r]);realms_[r]->setCheckable(true);realms_[r]->setToolTip(QString("%1 Realm (Page Up / Page Down to switch reached realms)").arg(names[r]));connect(realms_[r],&QPushButton::clicked,this,[this,r]{selectRealm(Realm(r));});}
    const std::array<QString,5> labels{"Spellbox","Grimoire","Character","Options","Spell Research"};for(int a=0;a<5;++a){auxiliary_[a]=button(QString("realmViewerAuxiliary%1").arg(a),labels[a]);auxiliary_[a]->setAccessibleName(labels[a]);connect(auxiliary_[a],&QPushButton::clicked,this,[this,a]{cancelTravel();emit auxiliaryRequested(AuxiliaryAction(a));});}
    enter_=button("realmViewerEnter","Open Region");cancel_=button("realmViewerCancel","Cancel");connect(enter_,&QPushButton::clicked,this,&RealmViewerWidget::enter);connect(cancel_,&QPushButton::clicked,this,[this]{cancelTravel();emit cancelled();});
    replay_=button("realmViewerReplay","Replay map");replay_->setAccessibleName("Replay selected map");
    connect(replay_,&QPushButton::clicked,this,&RealmViewerWidget::replay);
    heading_=new QLabel(this);heading_->setObjectName("realmViewerHeading");heading_->setTextFormat(Qt::PlainText);heading_->setAlignment(Qt::AlignCenter);heading_->setStyleSheet("color:#fff5d6;background:rgba(20,20,20,175);");populate();
}
bool RealmViewerWidget::valid(const Campaign& c) {
    const int active=int(c.realm);if(active<0||active>2||!c.realmAvailable[active]||!line(c.id,128)||!line(c.name,256))return false;
    QSet<QString> ids;const auto maximum=c.regionLimits;
    for(int limit:maximum)if(limit<1||limit>19)return false;
    for(int r=0;r<3;++r){if(c.regions[r].size()>maximum[r])return false;QSet<int> art;bool selection=c.selectedRegionIds[r].isEmpty();for(const auto& region:c.regions[r]){
        if(!line(region.id,128)||!line(region.name,256)||ids.contains(region.id)||region.artworkNumber<1||region.artworkNumber>maximum[r]||art.contains(region.artworkNumber)||region.flagArtworkIndex< -1||region.flagArtworkIndex>88||region.flagPosition.x()<0||region.flagPosition.x()>752||region.flagPosition.y()<0||region.flagPosition.y()>548)return false;
        if(region.flagAnimationSequence<-1||region.flagAnimationSequence>57)return false;
        if(region.flagAnchor&&(region.flagAnchor->x()<0||region.flagAnchor->x()>799||region.flagAnchor->y()<0||region.flagAnchor->y()>599))return false;
        if(region.shipTargetRealm<-1||region.shipTargetRealm>2)return false;
        if((region.replayAvailable||region.result.has_value())&&!region.completed)return false;
        if(region.result&&(region.result->experience>1000000000u||region.result->maxExperience>1000000000u||region.result->difficulty<0||region.result->difficulty>3))return false;
        if(region.ingredients){
            if(region.ingredients->size()>21)return false;
            QSet<QString> ingredients;
            for(const auto& item:*region.ingredients){
                if(!line(item.id,128)||!line(item.name,128)||ingredients.contains(item.id))return false;
                ingredients.insert(item.id);
            }
        }
        if(region.artifacts){
            if(region.artifacts->size()>25)return false;
            QSet<QString> artifacts;
            for(const auto& item:*region.artifacts){
                if(!line(item.id,128)||!line(item.name,128)||artifacts.contains(item.id))return false;
                artifacts.insert(item.id);
            }
        }
        ids.insert(region.id);art.insert(region.artworkNumber);if(region.id==c.selectedRegionIds[r])selection=true;
    }if(!selection)return false;}
    return true;
}
bool RealmViewerWidget::setCampaign(const Campaign& campaign,QString* error) {
    if(!valid(campaign))return failure(error,"Invalid supplied Realm Viewer campaign");
    cancelTravel();
    hoveredRegion_.clear();hoveredChromeTooltip_.clear();hoverMapPos_={-1,-1};
    hoveredCanvasTitle_.clear();hoveredCanvasLines_.clear();
    setToolTip({});unsetCursor();
    campaign_=campaign;for(int r=0;r<3;++r)if(campaign_.selectedRegionIds[r].isEmpty()&&!campaign_.regions[r].isEmpty())campaign_.selectedRegionIds[r]=campaign_.regions[r].first().id;
    populate();updateHoverCursor();if(error)error->clear();return true;
}
void RealmViewerWidget::setSmoothScaling(bool smooth) {
    if(smoothScaling_==smooth)return;
    smoothScaling_=smooth;
    update();
}
bool RealmViewerWidget::loadAssets(const QString& root,QString* error) {
    try {
        const auto fonts=mnm::ui::loadMenuFonts(root);
        const std::array<QString,3> names{"Celtic","Greek","Medieval"};std::array<QImage,3> maps;
        for(int r=0;r<3;++r)maps[r]=mnm::ui::loadMenuImage(root,"Interface/RealmViewer/800x600/"+names[r]+"_Map.bmp",{800,600});
        auto flags=mnm::ui::loadMenuSprites(root,"Interface/RealmViewer/Generic/flags.spr");auto buttons=mnm::ui::loadMenuSprites(root,"Interface/RealmViewer/Generic/RlmBtn.spr");
        if(flags.size()!=89||buttons.size()!=12)throw std::runtime_error("Unexpected Realm Viewer sprite frame counts");
        for(const auto& frame:flags)if(frame.image.isNull())throw std::runtime_error("Empty Realm Viewer flag frame");
        auto visuals=mnm::ui::loadRealmViewerVisuals(root,flags);
        const auto close=pair(buttons,0),open=pair(buttons,2),spellbox=pair(buttons,4),grimoire=pair(buttons,8),research=pair(buttons,6);
        (void)close;(void)open;(void)spellbox;(void)grimoire;(void)research;
        auto shared=mnm::ui::loadMenuSprites(root,"Sprites/Buttons.spr");
        (void)mnm::ui::spriteStates(shared,0);
        const auto tips=mnm::ui::loadMenuLayout(root,"Interface/RealmViewer","realmviewtooltip.cfg");if(tips.value("HEADER").value("ValidConfig")!="TRUE")throw std::runtime_error("Invalid Realm Viewer tooltip configuration");
        std::array<QString,5> labels;labels[4]="Spell Research";for(int i=0;i<4;++i)labels[i]=mnm::ui::textLabel(tips,QString::number(i));
        // Optional authentic animated cursors from Bitmaps/cursors.bmp + CFG/cursors.cfg.
        QHash<int,AnimatedCursorSpec> loadedCursors;
        LiveHudAssets cursorAssets;
        if(cursorAssets.load(root)){
            for(const int cid:{0,1,4,15,16}){
                auto frames=cursorAssets.cursorFrames(std::uint32_t(cid));
                if(!frames.empty()){
                    loadedCursors.insert(cid,{std::move(frames),std::max(1,cursorAssets.cursorDelayTicks(std::uint32_t(cid)))});
                }
            }
        }
        mnm::ui::installMenuFonts(this,fonts);
        maps_=std::move(maps);flags_=std::move(flags);rlmButtons_=std::move(buttons);sharedButtons_=std::move(shared);visuals_=std::move(visuals);
        customCursors_=std::move(loadedCursors);
        animationTick_=0;cancelTravel();hoveredRegion_.clear();hoveredChromeTooltip_.clear();hoverMapPos_={-1,-1};
        hoveredCanvasTitle_.clear();hoveredCanvasLines_.clear();
        setToolTip({});unsetCursor();
        enter_->setAccessibleName("Open selected region");
        for(int i=0;i<5;++i){auxiliary_[i]->setToolTip(labels[i]);auxiliary_[i]->setAccessibleName(labels[i]);}
        populate();updateHoverCursor();if(error)error->clear();return true;
    }catch(const std::exception& e){return failure(error,QString::fromUtf8(e.what()));}
}
const RealmViewerWidget::Region* RealmViewerWidget::findRegionById(int realm,const QString& id) const {
    if(realm<0||realm>2)return nullptr;
    for(const auto& region:campaign_.regions[realm])if(region.id==id)return &region;
    return nullptr;
}
const RealmViewerWidget::Region* RealmViewerWidget::findRegionByArtwork(int realm,int artwork) const {
    if(realm<0||realm>2)return nullptr;
    for(const auto& region:campaign_.regions[realm])if(region.artworkNumber==artwork)return &region;
    return nullptr;
}
const RealmViewerWidget::Region* RealmViewerWidget::selected() const {return findRegionById(int(campaign_.realm),campaign_.selectedRegionIds[int(campaign_.realm)]);}
bool RealmViewerWidget::selectRegion(const QString& id,QString* error) {
    const int r=int(campaign_.realm);
    for(const auto& region:campaign_.regions[r])if(region.id==id){
        const bool changed=campaign_.selectedRegionIds[r]!=id;
        campaign_.selectedRegionIds[r]=id;
        if(campaign_.authenticChrome&&region.available)startOrCompleteTravel(region,false);
        populate();
        if(error)error->clear();
        if(changed)emit selectionChanged(id);
        return true;
    }
    return failure(error,"Unknown region in selected realm");
}
bool RealmViewerWidget::selectRealm(Realm realm,QString* error) {
    const int r=int(realm);if(r<0||r>2||!campaign_.realmAvailable[r])return failure(error,"Unavailable supplied realm");
    const bool changed=realm!=campaign_.realm;cancelTravel();campaign_.realm=realm;hoveredRegion_.clear();setToolTip({});unsetCursor();populate();if(changed&&isVisible())focusFirstControl();if(error)error->clear();if(changed)emit realmChanged(realm);return true;
}
void RealmViewerWidget::activateRegionNow(const Region& region){
    if(!region.available)return;
    if(region.isShipNode&&region.shipTargetRealm>=0&&region.shipTargetRealm<=2){
        emit shipTravelRequested(Realm(region.shipTargetRealm));
        return;
    }
    emit regionRequested(Request{campaign_.id,region.id,campaign_.realm,region.artworkNumber});
}
void RealmViewerWidget::handleRegionClick(const QString& id){
    if(!campaign_.authenticChrome){
        selectRegion(id);
        return;
    }
    const int r=int(campaign_.realm);
    const Region* region=findRegionById(r,id);
    if(!region)return;
    if(!region->available){
        cancelTravel();
        selectRegion(id);
        emit regionBlocked(id);
        return;
    }
    // Single-clicking an owned/completed region just walks Cornelius there;
    // double-click or Replay revisits it.
    if(region->completed&&!region->isShipNode){
        selectRegion(id);
        return;
    }
    // Single-clicking an enemy frontier region (or exit ship) walks Cornelius along
    // the .FP road and automatically opens Region Entry (or sails) upon arrival.
    const bool changed=campaign_.selectedRegionIds[r]!=id;
    campaign_.selectedRegionIds[r]=id;
    populate();
    if(changed)emit selectionChanged(id);
    if(const Region* fresh=findRegionById(r,id))startOrCompleteTravel(*fresh,true);
}
void RealmViewerWidget::handleRegionDoubleClick(const QString& id){
    if(!campaign_.authenticChrome){
        selectRegion(id);
        enter();
        return;
    }
    const int r=int(campaign_.realm);
    const Region* region=findRegionById(r,id);
    if(!region)return;
    if(!region->available){
        cancelTravel();
        selectRegion(id);
        emit regionBlocked(id);
        return;
    }
    if(!travelPath_.isEmpty()&&travelTargetRegionId_==id){
        travelOpenOnArrival_=true;
        finishTravel(true);
        return;
    }
    if(region->completed&&!region->isShipNode){
        selectRegion(id);
        if(region->replayAvailable)replay();
        else enter();
    }
}
bool RealmViewerWidget::shouldDrawBorderForRegion(const Region& region) const {
    if(campaign_.authenticChrome){
        // Chaos.exe 0x005512c0: draw PCX border only on the hovered reachable region.
        return region.available&&region.id==hoveredRegion_;
    }
    return region.id==campaign_.selectedRegionIds[int(campaign_.realm)]||region.id==hoveredRegion_;
}
QString RealmViewerWidget::activeBorderRegionId() const {
    const int realm=int(campaign_.realm);
    if(realm<0||realm>2)return {};
    for(const auto& region:campaign_.regions[realm]){
        if(shouldDrawBorderForRegion(region))return region.id;
    }
    return {};
}
void RealmViewerWidget::cancelTravel(){
    travelPath_.clear();
    travelPathIndex_=0;
    travelTargetRegionId_.clear();
    travelTargetArtwork_=0;
    travelOpenOnArrival_=false;
}
void RealmViewerWidget::startOrCompleteTravel(const Region& target,bool openOnArrival){
    const int realm=int(campaign_.realm);
    if(!campaign_.authenticChrome||instantTravel_||realm<0||realm>2||visuals_.regions[realm].isEmpty()){
        for(auto& wiz:campaign_.wizards[realm]){
            if(wiz.isPlayer){
                wiz.locationArtwork=target.artworkNumber;
                wiz.ownsLocation=target.completed;
                break;
            }
        }
        cancelTravel();
        if(openOnArrival)activateRegionNow(target);
        return;
    }
    // If already mid-walk to the same destination and user activates again, arrive immediately.
    if(!travelPath_.isEmpty()&&travelTargetRegionId_==target.id&&openOnArrival){
        travelOpenOnArrival_=true;
        finishTravel(true);
        return;
    }
    int playerArtwork=0;
    for(const auto& wiz:campaign_.wizards[realm]){
        if(wiz.isPlayer){playerArtwork=wiz.locationArtwork;break;}
    }
    if(playerArtwork<=0||playerArtwork==target.artworkNumber){
        cancelTravel();
        if(openOnArrival)activateRegionNow(target);
        return;
    }
    const auto path=mnm::ui::findRealmTravelPath(visuals_.regions[realm],playerArtwork,target.artworkNumber);
    if(path.size()<2){
        for(auto& wiz:campaign_.wizards[realm]){
            if(wiz.isPlayer){
                wiz.locationArtwork=target.artworkNumber;
                wiz.ownsLocation=target.completed;
                break;
            }
        }
        cancelTravel();
        if(openOnArrival)activateRegionNow(target);
        return;
    }
    travelPath_=path;
    travelPathIndex_=0;
    travelTargetRegionId_=target.id;
    travelTargetArtwork_=target.artworkNumber;
    travelOpenOnArrival_=openOnArrival;
    update();
}
void RealmViewerWidget::finishTravel(bool triggerAction){
    const int realm=int(campaign_.realm);
    const QString targetId=travelTargetRegionId_;
    const int targetArtwork=travelTargetArtwork_;
    const bool shouldOpen=triggerAction&&travelOpenOnArrival_;
    cancelTravel();
    const Region* target=findRegionById(realm,targetId);
    for(auto& wiz:campaign_.wizards[realm]){
        if(wiz.isPlayer&&targetArtwork>0){
            wiz.locationArtwork=targetArtwork;
            wiz.ownsLocation=(target&&target->completed);
            break;
        }
    }
    update();
    if(shouldOpen&&target&&target->available)activateRegionNow(*target);
}
void RealmViewerWidget::enter(){
    const auto* region=selected();
    if(!region)return;
    if(!region->available){emit regionBlocked(region->id);return;}
    if(campaign_.authenticChrome&&!instantTravel_)startOrCompleteTravel(*region,true);
    else activateRegionNow(*region);
}
void RealmViewerWidget::replay(){const auto* region=selected();if(isEnabled()&&region&&region->completed&&region->replayAvailable)emit replayRequested(Request{campaign_.id,region->id,campaign_.realm,region->artworkNumber});}
void RealmViewerWidget::cycleRealmBy(int delta){
    const int cur=int(campaign_.realm);
    for(int step=1;step<=3;++step){
        const int next=(cur+delta*step+30)%3;
        if(next!=cur&&campaign_.realmAvailable[next]){selectRealm(Realm(next));return;}
    }
}
QString RealmViewerWidget::regionTooltip(const Region& region){
    QString text=region.name;
    if(region.isShipNode){
        if(region.shipTargetRealm>=0&&region.shipTargetRealm<=2){
            static const std::array<const char*,3> kRealms{"Celtic","Greek","Medieval"};
            text+=region.available
                ? QString("\nClick to sail to the %1 Realm").arg(kRealms[std::size_t(region.shipTargetRealm)])
                : QString("\nConquer the realm's final region to sail to %1").arg(kRealms[std::size_t(region.shipTargetRealm)]);
        }else{
            text+="\nArrival harbour";
        }
        return "<qt>"+text.toHtmlEscaped().replace('\n',"<br/>")+"</qt>";
    }
    if(!region.ownerName.isEmpty()){
        text+=QString("\nControlled by: %1").arg(region.ownerName);
    }
    if(region.result){
        const std::array<QString,4> levels{"Initiate","Apprentice","Adept","Wizard"};
        if(region.result->maxExperience>0){
            if(region.result->experience>=region.result->maxExperience){
                text+=QString("\nExperience earned: %1/%2 XP (Max XP)\nCompleted on: %3")
                    .arg(region.result->experience).arg(region.result->maxExperience).arg(levels[region.result->difficulty]);
            }else{
                text+=QString("\nExperience earned: %1/%2 XP (%3 XP remaining)\nCompleted on: %4")
                    .arg(region.result->experience).arg(region.result->maxExperience)
                    .arg(region.result->maxExperience-region.result->experience)
                    .arg(levels[region.result->difficulty]);
            }
        }else{
            text+=QString("\nExperience earned: %1 XP\nCompleted on: %2").arg(region.result->experience).arg(levels[region.result->difficulty]);
        }
    }else if(region.completed)text+="\nCompleted\nExperience earned: not recorded";
    else text+=region.completionKnown?"\nNot completed":"\nCompletion not recorded";
    if(region.ingredients){
        QStringList missing;int collected=0;
        for(const auto& item:*region.ingredients){if(item.collected)++collected;else missing.append(item.name);}
        const int total=region.ingredients->size();
        if(!total)text+="\nNo ingredients on this map";
        else if(missing.isEmpty())text+=QString("\nAll ingredients collected (%1/%1)").arg(total);
        else text+=QString("\nIngredients collected: %1/%2\nMissing: %3").arg(collected).arg(total).arg(missing.join(", "));
    }else text+="\nIngredients: not recorded";
    if(region.artifacts&&!region.artifacts->isEmpty()){
        QStringList missing;int collected=0;
        for(const auto& item:*region.artifacts){if(item.collected)++collected;else missing.append(item.name);}
        const int total=region.artifacts->size();
        if(missing.isEmpty())text+=QString("\nAll artifacts collected (%1/%1)").arg(total);
        else text+=QString("\nArtifacts collected: %1/%2\nMissing artifacts: %3").arg(collected).arg(total).arg(missing.join(", "));
    }
    if(region.replayAvailable)text+="\nSelect this region and choose Replay map.";
    else if(region.completed)text+="\nReplay unavailable";
    if(!region.available)text+="\nTravel unavailable";
    // Campaign titles are data, including titles that resemble rich text.
    return "<qt>"+text.toHtmlEscaped().replace('\n',"<br/>")+"</qt>";
}
void RealmViewerWidget::refreshChromeSprites(){
    if(rlmButtons_.size()!=12||sharedButtons_.isEmpty())return;
    const auto close=pair(rlmButtons_,0),open=pair(rlmButtons_,2),spellbox=pair(rlmButtons_,4),grimoire=pair(rlmButtons_,8),research=pair(rlmButtons_,6);
    if(campaign_.authenticChrome&&sharedButtons_.size()>=21){
        // Exact Chaos.exe 0x0054fda7 Buttons.spr triplets:
        // Spellbox=6..8, Grimoire=3..5, Character=0..2 (Celtic)/15..17 (Greek)/18..20 (Medieval), Options=12..14.
        const auto sp=mnm::ui::spriteStates(sharedButtons_,6);
        const auto gr=mnm::ui::spriteStates(sharedButtons_,3);
        const int charFirst=(campaign_.realm==Realm::Greek)?15:(campaign_.realm==Realm::Medieval?18:0);
        const auto ch=mnm::ui::spriteStates(sharedButtons_,charFirst);
        const auto op=mnm::ui::spriteStates(sharedButtons_,12);
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[0])->setSprites(sp,spriteCanvasSize(sp,{48,48}));
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[1])->setSprites(gr,spriteCanvasSize(gr,{48,48}));
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[2])->setSprites(ch,spriteCanvasSize(ch,{48,48}));
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[3])->setSprites(op,spriteCanvasSize(op,{48,48}));
        // Use cohesive medieval gold styling instead of flat gray RlmBtn.spr rectangles.
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[4])->clearSprites();
        cancel_->clearSprites();
        enter_->clearSprites();
    }else{
        cancel_->setSprites(close,{94,39});
        enter_->setSprites(open,{94,39});
        const auto character=mnm::ui::spriteStates(sharedButtons_,0);
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[0])->setSprites(spellbox,{94,39});
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[1])->setSprites(grimoire,{94,39});
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[2])->setSprites(character,{60,60});
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[3])->clearSprites();
        static_cast<mnm::ui::SpriteButton*>(auxiliary_[4])->setSprites(research,{94,39});
    }
}
void RealmViewerWidget::updateHeadingText(){
    const int realm=int(campaign_.realm);
    const Region* shown=hoveredRegion_.isEmpty()?selected():findRegionById(realm,hoveredRegion_);
    if(!shown)shown=selected();
    const QString fullTitle=shown?shown->name:campaign_.name;
    heading_->setToolTip(fullTitle);
    heading_->setAccessibleName(fullTitle);
    heading_->setText(QFontMetrics(heading_->font()).elidedText(fullTitle,Qt::ElideRight,qMax(1,heading_->width()-16)));
}
void RealmViewerWidget::populate() {
    const auto& model=campaign_.regions[int(campaign_.realm)];while(regions_.size()>model.size())delete regions_.takeLast();while(regions_.size()<model.size()){
        const int i=regions_.size();auto* b=new mnm::ui::SpriteButton({},this);b->setObjectName(QString("realmViewerRegion%1").arg(i));b->installEventFilter(this);b->setCursor(Qt::PointingHandCursor);b->setStyleSheet(mnm::ui::menuButtonStyle());connect(b,&QPushButton::clicked,this,[this,i]{if(i<campaign_.regions[int(campaign_.realm)].size())handleRegionClick(campaign_.regions[int(campaign_.realm)][i].id);});regions_.push_back(b);b->show();
    }
    const bool authentic=campaign_.authenticChrome;
    for(int r=0;r<3;++r){
        realms_[r]->setStyleSheet(authentic?kAuthenticRealmTabStyle:kLegacyButtonStyle);
        realms_[r]->setEnabled(campaign_.realmAvailable[r]);
        realms_[r]->setChecked(r==int(campaign_.realm));
    }
    replay_->setStyleSheet(authentic?kAuthenticActionStyle:kLegacyButtonStyle);
    cancel_->setStyleSheet(authentic?kAuthenticActionStyle:kLegacyButtonStyle);
    enter_->setStyleSheet(authentic?kAuthenticActionStyle:kLegacyButtonStyle);
    auxiliary_[4]->setStyleSheet(authentic?kAuthenticActionStyle:kLegacyButtonStyle);
    cancel_->setText(authentic?"Main Menu":"Cancel");
    heading_->setStyleSheet(authentic?kAuthenticHeadingStyle:"color:#fff5d6;background:rgba(20,20,20,175);");
    for(int i=0;i<regions_.size();++i){
        const auto& region=model[i];auto* b=regions_[i];
        b->setText(authentic?QString():region.name);
        b->setAccessibleName(region.name+(region.available?"":" — unavailable"));
        b->setToolTip(regionTooltip(region));
        b->setStyleSheet(authentic?kAuthenticHitButtonStyle:mnm::ui::menuButtonStyle());
        b->setVisible(!authentic||region.showFlag);
    }
    const auto* region=selected();
    enter_->setEnabled(region&&region->available);
    if(authentic&&region&&region->isShipNode&&region->shipTargetRealm>=0){
        static const std::array<const char*,3> kRealms{"Celtic","Greek","Medieval"};
        enter_->setText(QString("Sail: %1").arg(kRealms[std::size_t(region->shipTargetRealm)]));
        enter_->setToolTip(QString("Sail to %1").arg(region->name));
    }else{
        enter_->setText(authentic?"Enter":"Open Region");
        enter_->setToolTip(region&&region->available?QString("Enter %1").arg(region->name):QString("Select an available region"));
    }
    replay_->setVisible(region&&region->completed&&!region->isShipNode);
    replay_->setEnabled(region&&region->completed&&region->replayAvailable);
    replay_->setToolTip(region&&region->replayAvailable?"Replay this completed map":"Replay is unavailable for this map");
    for(int a=0;a<5;++a){auxiliary_[a]->setEnabled(!campaign_.id.isEmpty()&&campaign_.auxiliaryAvailable[a]);}
    refreshChromeSprites();
    refreshFlags();arrange();updateHeadingText();update();
}
QRect RealmViewerWidget::contentRect() const {return mnm::ui::menuContentRect(size());}
void RealmViewerWidget::arrange() {
    const auto canvas=contentRect();const double s=canvas.width()/800.0;auto place=[&](QWidget* widget,const QRect& r){widget->setGeometry(qRound(canvas.x()+r.x()*s),qRound(canvas.y()+r.y()*s),qRound(r.width()*s),qRound(r.height()*s));auto font=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Tooltip,s);widget->setFont(font);};
    const auto& model=campaign_.regions[int(campaign_.realm)];
    if(campaign_.authenticChrome){
        // Collision-free authentic 1998 Chaos.exe RealmView chrome layout (800x600 canvas):
        // Top-right 48x48 Buttons.spr bar at exact Chaos.exe coordinates (0x0054fda7):
        //   Options (592,4), Character (644,4), Grimoire (696,4), Spellbox (748,4)
        //   + compact medieval gold Spell Research button at (468,6,118,28)
        place(auxiliary_[4],{468,6,118,28});
        place(auxiliary_[3],{592,4,48,48});
        place(auxiliary_[2],{644,4,48,48});
        place(auxiliary_[1],{696,4,48,48});
        place(auxiliary_[0],{748,4,48,48});
        // Top-center realm travel tabs (208..454, y=6..34) — clear of all 40 flags across all 3 realms.
        for(int r=0;r<3;++r)place(realms_[r],{208+83*r,6,79,28});
        // Bottom action/title strip (96..560, y=558..592) — clear of Celtic 09 (57,558) and Medieval 17 (591,559).
        place(cancel_,{96,558,88,34});
        place(heading_,{188,558,278,34});
        place(enter_,{472,558,88,34});
        place(replay_,{472,522,88,30});
        for(int i=0;i<regions_.size();++i){
            const auto& reg=model[i];
            if(reg.flagAnchor){
                const int bx=std::clamp(reg.flagAnchor->x()-18,0,762);
                const int by=std::clamp(reg.flagAnchor->y()-48,0,548);
                place(regions_[i],QRect(bx,by,38,50));
            }else{
                place(regions_[i],QRect(reg.flagPosition,QSize(48,52)));
            }
        }
    }else{
        for(int r=0;r<3;++r){place(realms_[r],{530+90*r,10,84,39});}
        place(heading_,{665,550,125,39});
        for(int i=0;i<regions_.size();++i)place(regions_[i],QRect(model[i].flagPosition,QSize(48,52)));
        place(cancel_,{10,550,94,39});place(enter_,{110,550,94,39});place(auxiliary_[0],{210,550,94,39});place(auxiliary_[4],{310,550,94,39});place(auxiliary_[1],{410,550,94,39});place(auxiliary_[2],{510,530,60,60});place(auxiliary_[3],{575,550,84,39});
        place(replay_,{110,505,130,35});
    }
    updateHeadingText();
    QWidget* previous=nullptr;for(auto* b:realms_){if(previous)QWidget::setTabOrder(previous,b);previous=b;}for(auto* b:regions_){QWidget::setTabOrder(previous,b);previous=b;}QWidget::setTabOrder(previous,enter_);QWidget::setTabOrder(enter_,replay_);previous=replay_;for(auto* b:auxiliary_){QWidget::setTabOrder(previous,b);previous=b;}QWidget::setTabOrder(previous,cancel_);
}
void RealmViewerWidget::focusFirstControl(){const auto& model=campaign_.regions[int(campaign_.realm)];for(int i=0;i<model.size();++i)if(model[i].id==campaign_.selectedRegionIds[int(campaign_.realm)]&&regions_[i]->isVisible()){regions_[i]->setFocus(Qt::OtherFocusReason);return;}cancel_->setFocus(Qt::OtherFocusReason);}
QPoint RealmViewerWidget::widgetToMapPoint(const QPoint& point) const {
    const auto canvas=contentRect();
    if(canvas.width()<1||canvas.height()<1)return {-1,-1};
    const int mx=int(qint64(point.x()-canvas.x())*800/canvas.width());
    const int my=int(qint64(point.y()-canvas.y())*600/canvas.height());
    return {std::clamp(mx,0,799),std::clamp(my,0,599)};
}
void RealmViewerWidget::updateHoverCursor(){
    if(!campaign_.authenticChrome||customCursors_.isEmpty())return;
    int cursorId=16; // Default pointer
    if(!hoveredRegion_.isEmpty()){
        if(const auto* reg=findRegionById(int(campaign_.realm),hoveredRegion_)){
            if(!reg->available)cursorId=15; // Invalid / locked
            else if(reg->completed||reg->isShipNode)cursorId=1; // Move / sail
            else cursorId=0; // Attack frontier enemy region
        }
    }else if(!hoveredChromeTooltip_.isEmpty()){
        cursorId=customCursors_.contains(4)?4:16;
    }
    auto it=customCursors_.constFind(cursorId);
    if(it==customCursors_.cend())it=customCursors_.constFind(16);
    if(it==customCursors_.cend()||it->frames.empty())return;
    const std::size_t idx=(animationTick_/quint64(std::max(1,it->delayTicks)))%it->frames.size();
    const QCursor& cur=it->frames[idx];
    setCursor(cur);
    for(auto* b:regions_)if(b->isVisible())b->setCursor(cur);
    if(auto defIt=customCursors_.constFind(4);defIt!=customCursors_.cend()&&!defIt->frames.empty()){
        const QCursor& btnCur=defIt->frames.front();
        for(auto* b:auxiliary_)b->setCursor(btnCur);
        for(auto* b:realms_)b->setCursor(btnCur);
        enter_->setCursor(btnCur);
        cancel_->setCursor(btnCur);
        replay_->setCursor(btnCur);
    }
}
void RealmViewerWidget::updateCanvasTooltipState(){
    hoveredCanvasTitle_.clear();
    hoveredCanvasLines_.clear();
    if(!campaign_.authenticChrome)return;
    if(!hoveredRegion_.isEmpty()){
        if(const auto* region=findRegionById(int(campaign_.realm),hoveredRegion_)){
            hoveredCanvasTitle_=region->name;
            if(region->isShipNode){
                if(region->shipTargetRealm>=0&&region->shipTargetRealm<=2){
                    static const std::array<const char*,3> kRealms{"Celtic","Greek","Medieval"};
                    hoveredCanvasLines_.append(region->available
                        ? QString("Click to sail to the %1 Realm").arg(kRealms[std::size_t(region->shipTargetRealm)])
                        : QString("Conquer final region to sail to %1").arg(kRealms[std::size_t(region->shipTargetRealm)]));
                }else{
                    hoveredCanvasLines_.append("Arrival harbour");
                }
                return;
            }
            if(!region->ownerName.isEmpty())
                hoveredCanvasLines_.append(QString("Controlled by: %1").arg(region->ownerName));
            if(region->result){
                const std::array<QString,4> levels{"Initiate","Apprentice","Adept","Wizard"};
                if(region->result->maxExperience>0){
                    if(region->result->experience>=region->result->maxExperience){
                        hoveredCanvasLines_.append(
                            QString("Best: %1/%2 XP (%3) — Max XP")
                                .arg(region->result->experience)
                                .arg(region->result->maxExperience)
                                .arg(levels[region->result->difficulty]));
                    }else{
                        hoveredCanvasLines_.append(
                            QString("Best: %1/%2 XP (%3) — %4 XP remaining")
                                .arg(region->result->experience)
                                .arg(region->result->maxExperience)
                                .arg(levels[region->result->difficulty])
                                .arg(region->result->maxExperience-region->result->experience));
                    }
                }else{
                    hoveredCanvasLines_.append(QString("Best: %1 XP (%2)").arg(region->result->experience).arg(levels[region->result->difficulty]));
                }
            }else if(region->completed){
                hoveredCanvasLines_.append("Completed");
            }else if(region->completionKnown){
                hoveredCanvasLines_.append(region->available?"Unconquered frontier":"Locked — conquer an adjacent region");
            }
            if(region->ingredients){
                QStringList missing;int collected=0;
                for(const auto& item:*region->ingredients){if(item.collected)++collected;else missing.append(item.name);}
                const int total=region->ingredients->size();
                if(!total)hoveredCanvasLines_.append("Ingredients: none on this map");
                else if(missing.isEmpty())hoveredCanvasLines_.append(QString("Ingredients: all collected (%1/%1)").arg(total));
                else hoveredCanvasLines_.append(QString("Ingredients (%1/%2) — Missing: %3").arg(collected).arg(total).arg(missing.join(", ")));
            }
            if(region->artifacts&&!region->artifacts->isEmpty()){
                QStringList missing;int collected=0;
                for(const auto& item:*region->artifacts){if(item.collected)++collected;else missing.append(item.name);}
                const int total=region->artifacts->size();
                if(missing.isEmpty())hoveredCanvasLines_.append(QString("Artifacts: all collected (%1/%1)").arg(total));
                else hoveredCanvasLines_.append(QString("Artifacts (%1/%2) — Missing: %3").arg(collected).arg(total).arg(missing.join(", ")));
            }
            if(region->replayAvailable)hoveredCanvasLines_.append("Click to travel • Double-click or Replay to revisit");
            else if(region->available)hoveredCanvasLines_.append("Click to travel & enter battle");
        }
        return;
    }
    if(!hoveredChromeTooltip_.isEmpty()){
        hoveredCanvasTitle_=hoveredChromeTooltip_;
    }
}
void RealmViewerWidget::paintCanvasTooltip(QPainter& p) const {
    if(!campaign_.authenticChrome||hoveredCanvasTitle_.isEmpty()||hoverMapPos_.x()<0)return;
    // Suppress map hover plaque while a modal dialogue overlay (e.g. Realm Map tutorial card)
    // is shown on top of the Realm Viewer so the tooltip never peeks out underneath it.
    if(const QWidget* top=window()){
        if(const auto* card=top->findChild<QWidget*>(QStringLiteral("nativeDialogueCard"));
           card && card->isVisible())
            return;
    }
    QFont titleFont=mnm::ui::menuFont(const_cast<RealmViewerWidget*>(this),mnm::ui::MenuFontRole::Tooltip,1.0);
    QFont bodyFont=titleFont;
    if(bodyFont.pixelSize()>9)bodyFont.setPixelSize(std::max(9,qRound(bodyFont.pixelSize()*0.88)));
    else if(bodyFont.pointSizeF()>8.5)bodyFont.setPointSizeF(bodyFont.pointSizeF()*0.88);
    const QFontMetrics titleFm(titleFont),bodyFm(bodyFont);
    constexpr int padX=10,padY=7,lineGap=3;
    int maxW=titleFm.horizontalAdvance(hoveredCanvasTitle_);
    int totalH=titleFm.height();
    for(const auto& lineText:hoveredCanvasLines_){
        maxW=std::max(maxW,bodyFm.horizontalAdvance(lineText));
        totalH+=lineGap+bodyFm.height();
    }
    const int boxW=std::clamp(maxW+padX*2,110,360);
    const int boxH=totalH+padY*2;
    int bx=hoverMapPos_.x()+18;
    int by=hoverMapPos_.y()+20;
    if(bx+boxW>792)bx=std::max(8,hoverMapPos_.x()-boxW-12);
    if(by+boxH>550)by=std::max(56,hoverMapPos_.y()-boxH-12);
    const QRect box(bx,by,boxW,boxH);
    p.save();
    // Drop shadow + dark parchment plaque + double gold trim matching authentic chrome.
    p.fillRect(box.translated(2,2),QColor(0,0,0,150));
    p.fillRect(box,QColor(18,13,8,236));
    p.setPen(QPen(QColor("#c8a55d"),1.2));
    p.drawRect(box);
    p.setPen(QPen(QColor(94,72,36,200),1.0));
    p.drawRect(box.adjusted(2,2,-2,-2));
    int y=box.y()+padY+titleFm.ascent();
    p.setFont(titleFont);
    p.setPen(QColor("#fff4d4"));
    p.drawText(box.x()+padX,y,titleFm.elidedText(hoveredCanvasTitle_,Qt::ElideRight,boxW-padX*2));
    y+=titleFm.descent();
    p.setFont(bodyFont);
    for(const auto& lineText:hoveredCanvasLines_){
        y+=lineGap+bodyFm.ascent();
        if(lineText.contains("all collected")||lineText.contains("Max XP"))p.setPen(QColor("#9fe69f"));
        else if(lineText.contains("Missing:")||lineText.contains("XP remaining"))p.setPen(QColor("#ffd480"));
        else if(lineText.startsWith("Locked"))p.setPen(QColor("#e2a090"));
        else p.setPen(QColor("#e8d8b5"));
        p.drawText(box.x()+padX,y,bodyFm.elidedText(lineText,Qt::ElideRight,boxW-padX*2));
        y+=bodyFm.descent();
    }
    p.restore();
}
bool RealmViewerWidget::event(QEvent* e){
    if(e->type()==QEvent::ToolTip&&campaign_.authenticChrome){
        e->accept();
        return true;
    }
    return QWidget::event(e);
}
bool RealmViewerWidget::eventFilter(QObject* watched,QEvent* event) {
    if(event->type()==QEvent::ToolTip&&campaign_.authenticChrome){
        return true;
    }
    auto* b=qobject_cast<QPushButton*>(watched);const int index=regions_.indexOf(static_cast<mnm::ui::SpriteButton*>(b));
    if(index>=0&&(event->type()==QEvent::Enter||event->type()==QEvent::MouseMove)){
        const auto& model=campaign_.regions[int(campaign_.realm)];
        if(index<model.size()){
            const bool changed=(hoveredRegion_!=model[index].id);
            hoveredRegion_=model[index].id;
            hoveredChromeTooltip_.clear();
            if(model[index].flagAnchor)hoverMapPos_=*model[index].flagAnchor;
            else hoverMapPos_=widgetToMapPoint(b->geometry().center());
            if(changed){updateHeadingText();updateCanvasTooltipState();updateHoverCursor();update();}
        }
    }else if(index>=0&&event->type()==QEvent::Leave){
        if(!hoveredRegion_.isEmpty()){hoveredRegion_.clear();hoverMapPos_={-1,-1};updateHeadingText();updateCanvasTooltipState();updateHoverCursor();update();}
    }else if(b&&index<0&&campaign_.authenticChrome&&event->type()==QEvent::Enter){
        const QString tip=b->toolTip();
        if(!tip.isEmpty()){
            hoveredRegion_.clear();
            hoveredChromeTooltip_=tip;
            hoverMapPos_=widgetToMapPoint(b->geometry().center());
            updateCanvasTooltipState();
            updateHoverCursor();
            update();
        }
    }else if(b&&index<0&&campaign_.authenticChrome&&event->type()==QEvent::Leave){
        if(!hoveredChromeTooltip_.isEmpty()){
            hoveredChromeTooltip_.clear();
            hoverMapPos_={-1,-1};
            updateCanvasTooltipState();
            updateHoverCursor();
            update();
        }
    }
    if(event->type()==QEvent::MouseButtonDblClick&&index>=0){handleRegionDoubleClick(campaign_.regions[int(campaign_.realm)][index].id);return true;}
    if(event->type()==QEvent::KeyPress){auto* key=static_cast<QKeyEvent*>(event);
        if(key->key()==Qt::Key_PageUp){if(!key->isAutoRepeat())cycleRealmBy(-1);return true;}
        if(key->key()==Qt::Key_PageDown){if(!key->isAutoRepeat())cycleRealmBy(1);return true;}
        if(key->key()==Qt::Key_Escape){if(!key->isAutoRepeat()){cancelTravel();emit cancelled();}return true;}
        if(key->key()==Qt::Key_Enter||key->key()==Qt::Key_Return){if(!key->isAutoRepeat()){if(index>=0){selectRegion(campaign_.regions[int(campaign_.realm)][index].id);enter();}else if(b)b->click();}return true;}
    }
    return QWidget::eventFilter(watched,event);
}
void RealmViewerWidget::keyPressEvent(QKeyEvent* key){
    if(key->key()==Qt::Key_PageUp){if(!key->isAutoRepeat())cycleRealmBy(-1);key->accept();return;}
    if(key->key()==Qt::Key_PageDown){if(!key->isAutoRepeat())cycleRealmBy(1);key->accept();return;}
    if(key->key()==Qt::Key_Escape){if(!key->isAutoRepeat()){cancelTravel();emit cancelled();}key->accept();}
    else QWidget::keyPressEvent(key);
}
QString RealmViewerWidget::regionAt(const QPoint& point) const {
    const auto canvas=contentRect();if(!canvas.contains(point)||canvas.width()<1||canvas.height()<1)return {};
    const QPoint map(int(qint64(point.x()-canvas.x())*800/canvas.width()),int(qint64(point.y()-canvas.y())*600/canvas.height()));
    const int realm=int(campaign_.realm);const auto& shapes=visuals_.regions[realm];
    // Stable artwork order resolves the small shared silhouette edges.
    for(int art=1;art<=shapes.size();++art)if(shapes[art-1].contains(map))for(const auto& region:campaign_.regions[realm])if(region.artworkNumber==art)return region.id;
    return {};
}
void RealmViewerWidget::refreshFlags(){
    const auto& model=campaign_.regions[int(campaign_.realm)];
    for(int i=0;i<regions_.size();++i){
        const auto& region=model[i];
        // In authentic mode, flags and wizard figures are drawn directly on the
        // 800x600 canvas at exact FP anchors in paintEvent; SpriteButtons serve
        // as transparent accessible hit/focus targets.
        if(campaign_.authenticChrome&&region.flagAnchor){
            regions_[i]->clearSprites();
            continue;
        }
        if(region.flagAnimationSequence>=0&&region.flagAnimationSequence<visuals_.animations.size()&&!visuals_.animations[region.flagAnimationSequence].frames.isEmpty()){
            auto f=mnm::ui::realmFlagFrame(visuals_.animations[region.flagAnimationSequence],animationTick_);
            f.origin-=QPoint(region.flagAnimationSequence==0?2:18,48);
            regions_[i]->setSprites({f,f,f},{48,52});
        }else if(region.flagArtworkIndex>=0&&!flags_.isEmpty()){
            // Only the supplied green flag (frame zero) opts into sequence zero.
            // Other caller-selected sprite ordinals retain their explicit identity.
            auto f=region.flagArtworkIndex==0&&!visuals_.animations.isEmpty()&&!visuals_.animations[0].frames.isEmpty()
                ?mnm::ui::realmFlagFrame(visuals_.animations[0],animationTick_):flags_[region.flagArtworkIndex];
            // ANI positions are relative to a foot anchor; the accessible flag
            // control has a top-left origin and a padded 48x52 logical canvas.
            if(region.flagArtworkIndex==0&&!visuals_.animations.isEmpty()&&!visuals_.animations[0].frames.isEmpty())f.origin-=QPoint(2,48);
            regions_[i]->setSprites({f,f,f},{48,52});
        }else regions_[i]->clearSprites();
    }
}
void RealmViewerWidget::advanceAnimation(){
    ++animationTick_;
    if(!travelPath_.isEmpty()){
        travelPathIndex_+=kTravelPointsPerTick;
        if(travelPathIndex_>=travelPath_.size()-1){
            finishTravel(true);
            refreshFlags();
            updateHoverCursor();
            update();
            return;
        }
    }
    refreshFlags();
    updateHoverCursor();
    update();
}
void RealmViewerWidget::mouseMoveEvent(QMouseEvent* e){
    const QPoint pt=e->position().toPoint();
    const auto id=regionAt(pt);
    const QPoint mapPt=widgetToMapPoint(pt);
    const bool movedInCanvas=campaign_.authenticChrome&&!id.isEmpty()&&(mapPt!=hoverMapPos_);
    if(id!=hoveredRegion_){
        hoveredRegion_=id;
        hoveredChromeTooltip_.clear();
        hoverMapPos_=id.isEmpty()?QPoint(-1,-1):mapPt;
        QString tip;
        for(const auto& region:campaign_.regions[int(campaign_.realm)])if(region.id==id)tip=regionTooltip(region);
        setToolTip(tip);
        if(!campaign_.authenticChrome||customCursors_.isEmpty())
            setCursor(id.isEmpty()?Qt::ArrowCursor:Qt::PointingHandCursor);
        else
            updateHoverCursor();
        updateHeadingText();
        updateCanvasTooltipState();
        update();
    }else if(movedInCanvas){
        hoverMapPos_=mapPt;
        update();
    }
    QWidget::mouseMoveEvent(e);
}
void RealmViewerWidget::mousePressEvent(QMouseEvent* e){if(e->button()==Qt::LeftButton){const auto id=regionAt(e->position().toPoint());if(!id.isEmpty()){handleRegionClick(id);focusFirstControl();e->accept();return;}}QWidget::mousePressEvent(e);}
void RealmViewerWidget::mouseDoubleClickEvent(QMouseEvent* e){if(e->button()==Qt::LeftButton){const auto id=regionAt(e->position().toPoint());if(!id.isEmpty()){handleRegionDoubleClick(id);e->accept();return;}}QWidget::mouseDoubleClickEvent(e);}
void RealmViewerWidget::leaveEvent(QEvent* e){hoveredRegion_.clear();hoveredChromeTooltip_.clear();hoverMapPos_={-1,-1};setToolTip({});if(!campaign_.authenticChrome||customCursors_.isEmpty())unsetCursor();else updateHoverCursor();updateHeadingText();updateCanvasTooltipState();update();QWidget::leaveEvent(e);}
void RealmViewerWidget::showEvent(QShowEvent* e){QWidget::showEvent(e);animationTimer_->start();}
void RealmViewerWidget::hideEvent(QHideEvent* e){animationTimer_->stop();QWidget::hideEvent(e);}
void RealmViewerWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);p.fillRect(rect(),Qt::black);const auto canvas=contentRect();const int realm=int(campaign_.realm);const auto& map=maps_[realm];
    p.setRenderHint(QPainter::SmoothPixmapTransform,smoothScaling_);
    if(!map.isNull())p.drawImage(canvas,map);
    p.save();p.setClipRect(canvas);p.translate(canvas.topLeft());p.scale(canvas.width()/800.0,canvas.height()/600.0);
    p.setRenderHint(QPainter::SmoothPixmapTransform,smoothScaling_);
    const auto& model=campaign_.regions[realm];const auto& shapes=visuals_.regions[realm];
    // 1. Highlight borders (original keyed PCX borders).
    // In authenticChrome mode, match Chaos.exe (0x005512c0): draw the PCX border
    // only on the currently hovered reachable region while keeping locked tooltips.
    for(const auto& region:model){
        if(region.artworkNumber<=shapes.size()&&shouldDrawBorderForRegion(region)){
            const auto& shape=shapes[region.artworkNumber-1];
            p.drawImage(shape.borderRect.topLeft(),shape.border);
        }
    }
    // 2. Subtle golden dotted trail when Cornelius is walking along an FP road.
    if(campaign_.authenticChrome&&!travelPath_.isEmpty()){
        p.save();
        p.setPen(QPen(QColor(255,226,130,190),2.0,Qt::DotLine,Qt::RoundCap));
        for(int k=std::max(0,travelPathIndex_);k+6<travelPath_.size();k+=6){
            p.drawLine(travelPath_[k],travelPath_[k+6]);
        }
        p.restore();
    }
    // 3. Authentic flags and wizard figures sorted by Y anchor for clean depth layering.
    if(campaign_.authenticChrome&&!flags_.isEmpty()){
        struct DrawSprite {int sortY;QPoint drawPos;QImage image;qreal opacity;};
        QVector<DrawSprite> sprites;
        // Flags for visible regions (Chaos.exe 0x005506a0: drawn at FP header anchor).
        for(const auto& region:model){
            if(!region.showFlag||!region.flagAnchor)continue;
            const QPoint anchor=*region.flagAnchor;
            mnm::ui::MenuSpriteFrame frame;
            if(region.flagAnimationSequence>=0&&region.flagAnimationSequence<visuals_.animations.size()&&!visuals_.animations[region.flagAnimationSequence].frames.isEmpty()){
                frame=mnm::ui::realmFlagFrame(visuals_.animations[region.flagAnimationSequence],animationTick_);
            }else if(region.flagArtworkIndex>=0&&region.flagArtworkIndex<flags_.size()){
                frame=flags_[region.flagArtworkIndex];
            }else continue;
            if(frame.image.isNull())continue;
            const qreal alpha=region.available||region.completed?1.0:0.55;
            sprites.push_back({anchor.y(),anchor-frame.origin,frame.image,alpha});
        }
        // Wizard figures (Chaos.exe 0x00550970 & 0x0054f95a):
        //   Owns location & stationary -> seq 40 + icon at flagAnchor (stands beside flag)
        //   Unowned location & stationary -> static standing pose centered at wizardSlots[slot]
        //     (uses seq 40 + icon's standing sprite with seq 50 + icon's slot displacement so
        //     idle Cornelius does not run his 12-frame walking cycle in place)
        //   Walking -> animated seq 50 + icon along travelPath
        QMap<int,int> slotCounter;
        for(const auto& wiz:campaign_.wizards[realm]){
            if(!wiz.visible)continue;
            const bool walking=wiz.isPlayer&&!travelPath_.isEmpty();
            const int seq=(!walking&&wiz.ownsLocation)?(40+wiz.iconIndex):(50+wiz.iconIndex);
            if(seq<0||seq>=visuals_.animations.size()||visuals_.animations[seq].frames.isEmpty())continue;
            mnm::ui::MenuSpriteFrame frame;
            if(walking){
                frame=mnm::ui::realmFlagFrame(visuals_.animations[seq],animationTick_);
            }else if(wiz.ownsLocation){
                frame=mnm::ui::realmFlagFrame(visuals_.animations[seq],0);
            }else{
                const auto& clip=visuals_.animations[seq];
                const int standSeq=40+wiz.iconIndex;
                int standSpriteIndex=-1;
                if(standSeq>=0&&standSeq<visuals_.animations.size()&&!visuals_.animations[standSeq].frames.isEmpty()){
                    standSpriteIndex=visuals_.animations[standSeq].frames.front().spriteIndex;
                }
                const mnm::ui::RealmFlagFrame* chosen=&clip.frames.front();
                if(standSpriteIndex>=0){
                    for(const auto& cand:clip.frames){
                        if(cand.spriteIndex==standSpriteIndex){chosen=&cand;break;}
                    }
                }
                frame=chosen->sprite;
            }
            if(frame.image.isNull())continue;
            QPoint anchor;
            if(walking){
                const int idx=std::clamp(travelPathIndex_,0,int(travelPath_.size()-1));
                anchor=travelPath_[idx];
            }else{
                const int art=wiz.locationArtwork;
                if(art>=1&&art<=shapes.size()){
                    if(wiz.ownsLocation){
                        anchor=shapes[art-1].flagAnchor;
                    }else{
                        const int slot=slotCounter[art]%4;
                        slotCounter[art]=slot+1;
                        anchor=shapes[art-1].wizardSlots[std::size_t(slot)];
                        if(anchor.isNull())anchor=shapes[art-1].flagAnchor+QPoint(-18,8);
                    }
                }else if(const auto* reg=findRegionByArtwork(realm,art);reg&&reg->flagAnchor){
                    anchor=*reg->flagAnchor;
                }else continue;
            }
            sprites.push_back({anchor.y()+1,anchor-frame.origin,frame.image,1.0});
        }
        std::stable_sort(sprites.begin(),sprites.end(),[](const DrawSprite& a,const DrawSprite& b){return a.sortY<b.sortY;});
        for(const auto& sp:sprites){
            const QPoint clampedPos(
                std::clamp(sp.drawPos.x(),2,std::max(2,798-sp.image.width())),
                std::clamp(sp.drawPos.y(),2,std::max(2,598-sp.image.height())));
            if(sp.opacity<0.999){p.save();p.setOpacity(sp.opacity);p.drawImage(clampedPos,sp.image);p.restore();}
            else p.drawImage(clampedPos,sp.image);
        }
    }
    paintCanvasTooltip(p);
    p.restore();
    if(!campaign_.authenticChrome){
        for(int i=0;i<model.size();++i){if(shapes.isEmpty()&&model[i].id==campaign_.selectedRegionIds[realm]){p.setPen(QPen(QColor("#ffdd88"),2));p.drawRect(regions_[i]->geometry().adjusted(-2,-2,2,2));}if(!model[i].available){p.setPen(Qt::white);p.drawLine(regions_[i]->geometry().topLeft(),regions_[i]->geometry().bottomRight());}}
    }
}
void RealmViewerWidget::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);arrange();}
