#include "../ntos.h"

/*
 * the types windows exports a pointer to, which drivers pass to ObReferenceObjectByHandle and friends. the window
 * station and desktop types are made by win32k here, the others by the kernel: each pointer is set when its type is
 * made, and stays null while nothing made it.
 */
KI_ALMOSTRO POBJECT_TYPE ExDesktopObjectType;
KI_ALMOSTRO POBJECT_TYPE ExWindowStationObjectType;
KI_ALMOSTRO POBJECT_TYPE ExActivationObjectType;
KI_ALMOSTRO POBJECT_TYPE ExCompositionObjectType;
KI_ALMOSTRO POBJECT_TYPE ExCoreMessagingObjectType;
KI_ALMOSTRO POBJECT_TYPE ExRawInputManagerObjectType;
KI_ALMOSTRO POBJECT_TYPE CmKeyObjectType;
KI_ALMOSTRO POBJECT_TYPE LpcPortObjectType;

void ExpNoteObjectType(POBJECT_TYPE type)
{
    static const struct {
        PCWSTR Name;
        POBJECT_TYPE *Export;
    } exported[] = {
        {L"Desktop", &ExDesktopObjectType},
        {L"WindowStation", &ExWindowStationObjectType},
        {L"ActivationObject", &ExActivationObjectType},
        {L"Composition", &ExCompositionObjectType},
        {L"CoreMessaging", &ExCoreMessagingObjectType},
        {L"RawInputManager", &ExRawInputManagerObjectType},
        {L"Key", &CmKeyObjectType},
        {L"ALPC Port", &LpcPortObjectType},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(exported); i++)
        if (!wcscmp(type->Name.Buffer, exported[i].Name) && !*exported[i].Export)
            *exported[i].Export = type;
}
