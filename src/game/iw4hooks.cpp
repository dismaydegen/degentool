#include "iw4hooks.h"
#include "server_commands.hpp"

#include <atomic>

namespace
{
	iw4::server_commands::Queue serverCommandQueue;

	enum class ServerCommandAvailability
	{
		NotInitialized,
		ModuleUnavailable,
		FrameHookUnavailable,
		SignatureMismatch,
		WaitingForFrame,
		ServerStateUnavailable,
		NoHostedMatch,
		InvalidClientCount,
		ReadFault,
		Ready
	};
	std::atomic<ServerCommandAvailability> serverCommandAvailability{
		ServerCommandAvailability::NotInitialized
	};

	bool serverCommandBindingsUsable() noexcept
	{
		if (!iw4::baseReady())
			return false;
		using namespace iw4::offsets::server_command;
		static const bool ok =
			iw4::signatureMatches(iw4::offsets::server_command::SV_GameSendServerCommand,
				SendSignature, sizeof(SendSignature))
			&& iw4::signatureMatches(BroadcastSite, BroadcastSignature, sizeof(BroadcastSignature))
			&& iw4::signatureMatches(AddCommand, AddCommandSignature, sizeof(AddCommandSignature))
			&& iw4::signatureMatches(RunningRegistration, RunningRegistrationSignature,
				sizeof(RunningRegistrationSignature));
		return ok;
	}

	bool readServerReady(int& count)
	{
		count = 0;
		if (!iw4::baseReady())
		{
			serverCommandAvailability.store(ServerCommandAvailability::ModuleUnavailable);
			return false;
		}
		if (!serverCommandBindingsUsable())
		{
			serverCommandAvailability.store(ServerCommandAvailability::SignatureMismatch);
			return false;
		}
		__try
		{
			using namespace iw4::offsets::server_command;
			const auto* dvar = *iw4::ptr<const unsigned char*>(sv_running);
			if (!dvar)
			{
				serverCommandAvailability.store(ServerCommandAvailability::ServerStateUnavailable);
				return false;
			}
			if (!dvar[iw4::offsets::dvarValue])
			{
				serverCommandAvailability.store(ServerCommandAvailability::NoHostedMatch);
				return false;
			}
			count = *iw4::ptr<const int>(clientCount);
			if (count <= 0 || count > iw4::server_commands::clientCapacity)
			{
				serverCommandAvailability.store(ServerCommandAvailability::InvalidClientCount);
				return false;
			}
			serverCommandAvailability.store(ServerCommandAvailability::Ready);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			serverCommandAvailability.store(ServerCommandAvailability::ReadFault);
			return false;
		}
	}

	bool readClientState(int clientNum, iw4::server_commands::ClientState& out)
	{
		if (clientNum < 0 || clientNum >= iw4::server_commands::clientCapacity)
			return false;
		__try
		{
			using namespace iw4::offsets::server_command;
			const auto client = iw4::va(clients)
				+ static_cast<std::uintptr_t>(clientNum) * clientStride;
			out.state = *reinterpret_cast<const int*>(client);
			out.sequence = *reinterpret_cast<const std::uint32_t*>(client + reliableSequence);
			out.acknowledged = *reinterpret_cast<const std::uint32_t*>(client + reliableAcknowledge);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	void sendServerCommand(int clientNum, int commandType, const char* command)
	{
		// The native wrapper handles the format string itself; command is literal text.
		using NativeSend = void(*)(int, int, const char*);
		reinterpret_cast<NativeSend>(iw4::va(
			iw4::offsets::server_command::SV_GameSendServerCommand))(clientNum, commandType, command);
	}
}

bool SV_GameSendServerCommand(int clientNum, int commandType, const char* command)
{
	return serverCommandQueue.enqueue(clientNum, commandType, command);
}

namespace iw4hooks
{
	void setServerCommandQueueActive(bool active)
	{
		ServerCommandAvailability availability;
		if (!iw4::baseReady())
			availability = ServerCommandAvailability::ModuleUnavailable;
		else if (!active)
			availability = ServerCommandAvailability::FrameHookUnavailable;
		else if (!serverCommandBindingsUsable())
			availability = ServerCommandAvailability::SignatureMismatch;
		else
			availability = ServerCommandAvailability::WaitingForFrame;

		serverCommandAvailability.store(availability);
		serverCommandQueue.setEnabled(availability == ServerCommandAvailability::WaitingForFrame);
	}

	void applyPendingServerCommands()
	{
		serverCommandQueue.drain({ readServerReady, readClientState, sendServerCommand });
	}

	bool serverCommandsReady()
	{
		return serverCommandQueue.ready();
	}

	const char* serverCommandUnavailableReason()
	{
		// UI consumers read this snapshot only; engine memory is inspected in Setup
		// and on Com_Frame, never while drawing the menu.
		if (serverCommandQueue.ready())
			return "No connected clients or server command queue full";

		switch (serverCommandAvailability.load())
		{
		case ServerCommandAvailability::NotInitialized:
			return "Server commands are not initialized yet";
		case ServerCommandAvailability::ModuleUnavailable:
			return "Server commands unavailable: game module not initialized";
		case ServerCommandAvailability::FrameHookUnavailable:
			return "Server commands unavailable: game frame hook not installed";
		case ServerCommandAvailability::SignatureMismatch:
			return "Server commands unavailable: engine signature mismatch";
		case ServerCommandAvailability::WaitingForFrame:
			return "Server commands are waiting for the next game frame";
		case ServerCommandAvailability::ServerStateUnavailable:
			return "Server commands unavailable: server state not initialized";
		case ServerCommandAvailability::NoHostedMatch:
			return "Server commands require a match hosted on this PC";
		case ServerCommandAvailability::InvalidClientCount:
			return "Server commands unavailable: invalid client count";
		case ServerCommandAvailability::ReadFault:
			return "Server commands unavailable: server-state read failed";
		case ServerCommandAvailability::Ready:
			return "No connected clients or server command queue full";
		}
		return "Server commands unavailable";
	}

	std::size_t pendingServerCommands()
	{
		return serverCommandQueue.pending();
	}
}
