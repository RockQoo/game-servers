#include "pch.h"
#include "Processor/ProcessorIds.h"

WorldProcessorIds& Ids()
{
    static WorldProcessorIds s_ids;
    return s_ids;
}
