#pragma once

// =============================================================================
// Pequenas funções de rede usadas pelos componentes UDP, TCP e de sensores.
// =============================================================================

#include "CoreMinimal.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "Sockets.h"
#include "SocketSubsystem.h"

namespace ROVNet
{
	/** Fecha e destrói um socket (se existir) e zera o ponteiro */
	inline void DestroySocket(FSocket*& Socket)
	{
		if (Socket)
		{
			Socket->Close();
			ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
			Socket = nullptr;
		}
	}

	/** Manda um texto (UTF-8) num datagrama UDP para cada endereço da lista, na mesma porta */
	inline void SendToAll(FSocket* Socket, const FString& Text, const TArray<FIPv4Address>& Addresses, int32 Port)
	{
		if (!Socket || Port <= 0)
		{
			return;
		}
		const FTCHARToUTF8 Utf8(*Text);
		for (const FIPv4Address& Address : Addresses)
		{
			const TSharedRef<FInternetAddr> Target = FIPv4Endpoint(Address, Port).ToInternetAddr();
			int32 BytesSent = 0;
			Socket->SendTo(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length(), BytesSent, *Target);
		}
	}
}
