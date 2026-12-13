#pragma once

#include "UnitTest.h"

class TagGridPathTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _cellPolygon_data();
    void _cellPolygon();
    void _validation_data();
    void _validation();
    void _lanesOnRowsInFlownOrder_data();
    void _lanesOnRowsInFlownOrder();
    void _lanesOnRowsAtEveryHeading();
    void _leadInOutBetweenRows_data();
    void _leadInOutBetweenRows();
    void _invalidGridHasNoLanes();
    void _estimatedTime();
};
