#include "save_game_summary.hpp"
#include "live_storage_menu_controller.hpp"
#include "../protocols/include/mnm/menu_v13.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QFontMetrics>
#include <QPushButton>
#include <QTemporaryDir>
#include <QtEndian>
#include <cstring>
#include <cstdio>
#include <stdexcept>

struct LiveMenuSessionTestAccess {
    static void root(LiveMenuSession& s,const QString& root){s.root_=root;}
    static MenuBridge& initialize(LiveMenuSession& s,const QString& path){
        s.bridge_=std::make_unique<MenuBridge>();
        if(!s.bridge_->create(path,false,false,false,false,false,false,false,false,false,false,false,true))throw std::runtime_error("Create storage peer");
        s.active_=true;s.clock_.start();return *s.bridge_;
    }
    static void poll(LiveMenuSession& s){s.poll();}
};
static void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static void write(const QString& path,const QByteArray& bytes){QFile file(path);require(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size(),"Write synthetic menu fixture");}
static void menuAssets(const QString& game){
    require(QDir().mkpath(game+"/CFG"),"Menu text directory");
    write(game+"/CFG/interface screens text.cfg","[STRINGS]\nSTR_01=Load Game\nSTR_11=Cancel\nSTR_47=Load\nSTR_75=Save Game\nSTR_83=Save\nSTR_94=Delete\n");
    for(bool saving:{false,true}){
        const auto folder=game+(saving?"/Interface/SaveGame":"/Interface/LoadGame");
        require(QDir().mkpath(folder+"/800x600"),"Menu art directory");
        QImage image(800,600,QImage::Format_RGB32);image.fill(QColor("#b39a6a"));
        require(image.save(folder+"/800x600/Fixture 800-600.JPG","JPG"),"Synthetic parchment");
        const auto artwork=qEnvironmentVariable("MNM_SAVE_DETAILS_ARTWORK_ROOT");
        if(!artwork.isEmpty()){
            const auto title=saving?QString("Save Game"):QString("Load Game");
            QFile original(QDir(artwork).filePath("Interface/"+(saving?QString("SaveGame"):QString("LoadGame"))+"/800x600/"+title+" 800-600.JPG"));
            require(original.open(QIODevice::ReadOnly),"Read optional installed artwork");
            write(folder+"/800x600/Fixture 800-600.JPG",original.readAll());
        }
        QByteArray layout("[GLOBALS]\nBackgroundFile=Fixture\n[TEXT_2]\nRect2=230,55,575,102\nFont=LARGE\nTextFlags=CENTRE\nText=");
        layout+=saving?"75\n":"1\n";
        layout+="[EDITBOX_1]\nRect2=163,150,637,192\nFont=SMALL\n[LISTBOX_1]\nRect2=165,233,635,500\nFont=SMALL\n[TEXTBUTTON_1]\nRect2=70,530,220,580\nFont=LARGE\nText=";
        layout+=saving?"83\n":"47\n";
        layout+="[TEXTBUTTON_2]\nRect2=580,530,730,580\nFont=LARGE\nText=11\n";
        if(saving)layout+="[TEXTBUTTON_3]\nRect2=325,530,475,580\nFont=LARGE\nText=94\n";
        write(folder+(saving?"/screen (Save Game).cfg":"/screen (Load Game).cfg"),layout);
    }
}
static void campaignLoadDetails(const QString& root,const QString& summary){
    LiveMenuSession session("/unused");LiveMenuSessionTestAccess::root(session,root);
    QTemporaryDir temporary(QDir(root).filePath("storage-peer-XXXXXX"));require(temporary.isValid(),"Create peer directory");
    const auto channel=temporary.filePath("campaign-storage.bin");auto& bridge=LiveMenuSessionTestAccess::initialize(session,channel);
    QFile peer(channel);require(peer.open(QIODevice::ReadWrite),"Open storage peer");auto* bytes=peer.map(0,MNM_MENU_V13_SIZE);require(bytes,"Map storage peer");
    auto put=[&](int word,quint32 value){qToLittleEndian(value,bytes+word*4);};
    quint32 sequence=0;
    auto state=[&](quint32 generation,quint32 ack,quint32 screen,bool ready,quint32 depth){
        put(32,++sequence);put(33,generation);put(34,screen);put(35,ready);put(36,ack);put(37,MNM_MENU_OK);put(38,123);
        auto* storage=bytes+MNM_MENU_V13_STORAGE;std::memset(storage,0,MNM_MENU_V13_STORAGE_SIZE);
        const quint32 fields[]={screen,depth==3?3u:17u,depth,5,0,0,2,1};
        for(int i=0;i<8;++i)put(MNM_MENU_V13_STORAGE/4+i,fields[i]);
        std::memcpy(storage+32,"campaign",9);std::memcpy(storage+160,"campaign",9);std::memcpy(storage+288,"corrupt",8);
        put(32,++sequence);
    };
    LoadGameWidget load;SaveGameWidget save;LiveStorageMenuController controller(session,load,save);int presented=0,original=0;
    session.stateChanged=[&](const auto& state){require(controller.present(state),"Present storage state");if(state.ready&&state.screen==MNM_MENU_LOAD_SCREEN)++presented;};
    session.originalViewportRequested=[&]{++original;};
    state(1,0,3,true,3);LiveMenuSessionTestAccess::poll(session);require(session.request(MNM_MENU_OPEN_LOAD),"Main opens Load");
    state(2,1,MNM_MENU_LOAD_SCREEN,true,3);LiveMenuSessionTestAccess::poll(session);
    auto* details=load.findChild<QLabel*>("loadGameDetails");require(presented==1&&details->text()==summary,"Main Load metadata");
    require(session.requestStorage(MNM_MENU_STORAGE_ACCEPT,1),"Main Load accepts selected save");
    state(3,2,0,false,0);LiveMenuSessionTestAccess::poll(session);require(original==1,"Loaded campaign uses original viewport");
    // Original Realm Options opens Load without a native Mini request.
    state(4,2,MNM_MENU_LOAD_SCREEN,true,5);LiveMenuSessionTestAccess::poll(session);
    require(presented==2&&details->text()==summary&&load.selectedSaveId()=="1","Realm Options restores the same metadata-enabled Load screen");
    load.findChild<QListWidget*>("loadGameList")->setCurrentRow(1);
    require(details->text().contains("Location\nUnavailable"),"Realm Load row changes refresh metadata");
    MenuBridge::State observed;
    for(quint32 depth:{4u,7u}){state(5,2,MNM_MENU_LOAD_SCREEN,true,depth);require(!bridge.read(observed),"Unknown storage depth refused");}
    state(6,2,MNM_MENU_LOAD_SCREEN,true,5);LiveMenuSessionTestAccess::poll(session);
    load.findChild<QPushButton*>("loadGameCancel")->click();
    require(qFromLittleEndian<quint32>(bytes+28)==3&&qFromLittleEndian<quint32>(bytes+32)==MNM_MENU_STORAGE_CANCEL,"Realm Load Cancel publishes one original action");
    state(7,3,0,false,0);LiveMenuSessionTestAccess::poll(session);require(original==2,"Cancel hands control back to original Realm Options");
    state(8,3,MNM_MENU_LOAD_SCREEN,true,6);LiveMenuSessionTestAccess::poll(session);
    require(presented==4&&details->text()==summary,"Mission Load metadata remains available");
    require(session.requestStorage(MNM_MENU_STORAGE_CANCEL),"Mission Load Cancel remains available");
    state(9,4,0,false,0);LiveMenuSessionTestAccess::poll(session);
    state(10,4,MNM_MENU_SAVE_SCREEN,true,5);LiveMenuSessionTestAccess::poll(session);
    require(save.findChild<QLabel*>("saveGameDetails")->text()==summary,"Realm Save shows selected-save metadata");
    require(session.requestStorage(MNM_MENU_STORAGE_ACCEPT,0,"new-save"),"Realm Save retains original write request");
    require(!session.requestStorage(MNM_MENU_STORAGE_ACCEPT,0,"new-save"),"Realm Save never repeats a pending write");
    peer.unmap(bytes);
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        require(argc==2,"Expected independently generated save fixture directory");
        const auto root=QString::fromLocal8Bit(argv[1]),game=QDir(root).filePath("game");
        const auto summary=describeSavedGame(game,"campaign");
        require(summary.contains("Celtic — Forest of Pain")&&summary.contains("Campaign map")&&summary.contains("2 of 5 territories controlled")&&summary.contains("Saved\n"),"Campaign location/progress/date");
        require(describeSavedGame(game,"mission").contains("Mission in progress"),"World marker distinguishes active mission");
        const auto invalid=describeSavedGame(game,"corrupt");
        require(invalid.contains("Location\nUnavailable")&&!invalid.contains("Celtic")&&invalid.contains("Saved\n"),"Corrupt save retains timestamp but supplies no campaign claim");
        require(describeSavedGame(game,"unknown").contains("Location\nUnavailable"),"Unknown realm must not invent a location");
        require(describeSavedGame(game,"invalid-player").contains("Location\nUnavailable"),"Invalid player must not index wizard arrays");
        require(describeSavedGame(game,"invalid-owner").contains("Realm progress\nUnavailable"),"Invalid territory owner must not grant progress");
        require(describeSavedGame(game,"region-zero").contains("Location\nCeltic\nCampaign map"),"Region0 has no inferred mission name");
        require(describeSavedGame(game,"region-high").contains("Region 19"),"Missing title falls back to region number");
        require(describeSavedGame(game,"missing")=="Details unavailable for this save.","Missing save");
        require(describeSavedGame(game,"../outside")=="Details unavailable for this save.","Path traversal refused");
        const auto noConfig=describeSavedGame(QDir(root).filePath("no-config"),"campaign");
        require(noConfig.contains("Celtic — Region 2")&&noConfig.contains("Realm progress\nUnavailable"),"Missing catalog/config must not manufacture progress");
        for(const auto& count:QStringList{"-2147483648","2147483647","1","21","not-a-number"})
            require(describeSavedGame(QDir(root).filePath("invalid-config/"+count),"campaign").contains("Realm progress\nUnavailable"),"Malformed count must not overflow or manufacture progress");
        LiveMenuSession session("/unused");LiveMenuSessionTestAccess::root(session,root);
        LoadGameWidget load;SaveGameWidget save;LiveStorageMenuController controller(session,load,save);
        menuAssets(game);campaignLoadDetails(root,summary);QString error;require(load.loadAssets(game,&error)&&save.loadAssets(game,&error),"Load actual widget layout with synthetic artwork");
        MenuBridge::State state;state.ready=1;state.generation=1;state.screen=MNM_MENU_LOAD_SCREEN;
        state.storage.names={"campaign","corrupt"};state.storage.selected=1;
        require(controller.present(state),"Load presentation");
        auto* loadDetails=load.findChild<QLabel*>("loadGameDetails");auto* loadList=load.findChild<QListWidget*>("loadGameList");
        require(loadDetails&&loadDetails->text()==summary&&load.selectedSaveId()=="1","Initial selected row reads its own saved metadata");
        loadList->setCurrentRow(1);require(loadDetails->text()==invalid&&load.selectedSaveId()=="2","Changing row refreshes metadata without changing engine row ID");
        load.findChild<QLineEdit*>("loadGameFileName")->setText("not-a-save");
        require(loadDetails->text().startsWith("Select a save")&&load.selectedSaveId().isEmpty(),"Typed unmatched name clears stale details");
        state.generation=2;state.screen=MNM_MENU_SAVE_SCREEN;state.storage.fileName="campaign";
        require(controller.present(state),"Save presentation");
        auto* saveDetails=save.findChild<QLabel*>("saveGameDetails");
        require(saveDetails&&saveDetails->text()==summary&&save.selectedSaveId()=="1","Overwrite target shows its saved state");
        save.findChild<QLineEdit*>("saveGameFileName")->setText("new-save");
        require(saveDetails->text().startsWith("Select a save")&&save.selectedSaveId().isEmpty(),"New filename does not inherit old progress");
        load.resize(800,600);load.show();app.processEvents();
        require(loadDetails->geometry().left()>loadList->geometry().right()&&loadDetails->geometry().bottom()<=500,"Details and filename list do not overlap");
        require(loadList->geometry().left()==165&&loadDetails->geometry().right()==634,"Both panels stay inside original artwork frame");
        load.findChild<QLineEdit*>("loadGameFileName")->setText("campaign");
        const auto bounds=QFontMetrics(loadDetails->font()).boundingRect(loadDetails->contentsRect().adjusted(10,10,-10,-10),Qt::TextWordWrap,loadDetails->text());
        require(bounds.height()<=loadDetails->height()-20,"Complete summary fits normal layout");
        require(load.grab().save(QDir(root).filePath("load-details.png")),"Capture selected-save screen");
        save.resize(800,600);save.show();save.findChild<QLineEdit*>("saveGameFileName")->setText("campaign");app.processEvents();
        require(save.grab().save(QDir(root).filePath("save-details.png")),"Capture overwrite target details");
        std::puts("Saved-game details: bounded read-only decoding, unavailable metadata, row selection, typing and layout passed");return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"Save details: %s\n",e.what());return 1;}
}
