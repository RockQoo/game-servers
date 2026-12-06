#include "pch.h"
#include "Processor/ProcessorIds.h"

ZoneProcessorIds& Ids()
{
    static ZoneProcessorIds s_ids;
    return s_ids;
}
