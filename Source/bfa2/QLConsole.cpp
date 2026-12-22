#include "QLConsole.h"

bool UQLConsole::InputChar(FInputDeviceId DeviceId, const FString& Unicode)
{
	// the console keys' characters (^ and the degree sign on German keyboards and ` on others) never go into the line
	FString Text = Unicode.Replace(TEXT("^"), TEXT("")).Replace(TEXT("\u00B0"), TEXT("")).Replace(TEXT("`"), TEXT(""));
	if (Text.IsEmpty())
	{
		return true;
	}
	return Super::InputChar(DeviceId, Text);
}
