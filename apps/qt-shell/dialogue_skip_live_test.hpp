#pragma once
#include "campaign_smoke_test.hpp"
void installDialogueSkipLiveTest(QApplication&,QMainWindow&,LiveMenuSession&,const QString&,
                                std::function<CampaignPresentationProbe()>);
