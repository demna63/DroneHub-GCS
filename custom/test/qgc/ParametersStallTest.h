#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

/// The connection does not wait for ever for parameters that nobody asks for any more
class ParametersStallTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _loadedBeforeItsTurn();
    void _missingOneWhileOthersCome_data();
    void _missingOneWhileOthersCome();
    void _warningUntilTheMissingOneComes();
    void _connectedWithoutTheMissingOne();
    void _noAnswerToTheList();
    void _readyOnceOnHighLatencyLink();
    void _noQuestionsOnHighLatencyLink();
    void _listAgainAfterHighLatencyLink_data();
    void _listAgainAfterHighLatencyLink();
    void _readyAgainAfterHighLatencyLink();
    void _noListWhileArmed_data();
    void _noListWhileArmed();
    void _unansweredListNotAgainWhileArmed_data();
    void _unansweredListNotAgainWhileArmed();
    void _retriesEndWhenArmed();
    void _lostLinkIsNotSilence();
    void _stalledOnlyOnce();
};
