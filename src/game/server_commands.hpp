#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <new>
#include <string>
#include <utility>

namespace iw4::server_commands
{
	inline constexpr int clientCapacity = 18;
	inline constexpr std::size_t commandCapacity = 1024; // Includes the terminating NUL.
	inline constexpr std::size_t maxQueuedPerClient = 1024;
	inline constexpr std::size_t maxPerClientPerFrame = 8;
	inline constexpr std::uint32_t maxOutstanding = 32;

	struct ClientState
	{
		int state = 0;
		std::uint32_t sequence = 0;
		std::uint32_t acknowledged = 0;
	};

	struct EngineApi
	{
		bool (*serverReady)(int& clientCount) = nullptr;
		bool (*clientState)(int clientNum, ClientState& out) = nullptr;
		void (*send)(int clientNum, int commandType, const char* command) = nullptr;
	};

	// Producers only copy into this queue. Call drain from the game thread;
	// native callbacks must not re-enter the queue while its mutex is held.
	class Queue
	{
	public:
		void setEnabled(bool enabled)
		{
			std::lock_guard<std::mutex> lock(mutex_);
			enabled_ = enabled;
			if (!enabled)
				clear();
		}

		bool ready() const
		{
			std::lock_guard<std::mutex> lock(mutex_);
			return ready_;
		}

		std::size_t pending() const
		{
			std::lock_guard<std::mutex> lock(mutex_);
			std::size_t count = 0;
			for (const auto& queue : queues_)
				count += queue.size();
			return count;
		}

		bool enqueue(int clientNum, int commandType, const char* command)
		{
			if (clientNum < -1 || clientNum >= clientCapacity ||
				(commandType != 0 && commandType != 1) || !command)
				return false;

			std::size_t length = 0;
			while (length < commandCapacity && command[length])
				++length;
			if (length == 0 || length == commandCapacity)
				return false;

			std::lock_guard<std::mutex> lock(mutex_);
			if (!enabled_ || !ready_)
				return false;

			std::array<int, clientCapacity> targets{};
			std::size_t targetCount = 0;
			for (int i = 0; i < clientCapacity; ++i)
			{
				if ((clientNum == -1 || clientNum == i) && connected_[i])
				{
					if (queues_[i].size() >= maxQueuedPerClient)
						return false;
					targets[targetCount++] = i;
				}
			}
			if (targetCount == 0)
				return false;

			std::size_t added = 0;
			try
			{
				const Command copy{ commandType, std::string(command, length) };
				for (; added < targetCount; ++added)
					queues_[targets[added]].push_back(copy);
			}
			catch (const std::bad_alloc&)
			{
				while (added != 0)
					queues_[targets[--added]].pop_back();
				return false;
			}
			return true;
		}

		void drain(const EngineApi& api)
		{
			std::lock_guard<std::mutex> lock(mutex_);
			int clientCount = 0;
			if (!enabled_ || !api.serverReady || !api.clientState || !api.send ||
				!api.serverReady(clientCount) || clientCount <= 0 || clientCount > clientCapacity)
			{
				clear();
				return;
			}
			ready_ = true;

			// Refresh every client before processing any pending commands. This
			// also supplies producers with a current snapshot when the queue is empty.
			for (int i = 0; i < clientCapacity; ++i)
			{
				ClientState state;
				connected_[i] = i < clientCount && api.clientState(i, state) && isConnected(state);
				if (!connected_[i])
					queues_[i].clear();
			}

			for (int i = 0; i < clientCount; ++i)
			{
				auto& queue = queues_[i];
				for (std::size_t sent = 0; sent < maxPerClientPerFrame && !queue.empty(); ++sent)
				{
					ClientState state;
					if (!api.clientState(i, state) || !isConnected(state))
					{
						connected_[i] = false;
						queue.clear();
						break;
					}
					const Command& command = queue.front();
					if ((command.type == 0 && state.state != 5) ||
						static_cast<std::uint32_t>(state.sequence - state.acknowledged) >= maxOutstanding)
						break;
					api.send(i, command.type, command.text.c_str());
					queue.pop_front();
				}
			}
		}

	private:
		struct Command
		{
			int type;
			std::string text;
		};

		static bool isConnected(const ClientState& state)
		{
			return state.state >= 4 && state.state <= 5;
		}

		void clear()
		{
			ready_ = false;
			connected_.fill(false);
			for (auto& queue : queues_)
				queue.clear();
		}

		mutable std::mutex mutex_;
		bool enabled_ = false;
		bool ready_ = false;
		std::array<bool, clientCapacity> connected_{};
		std::array<std::deque<Command>, clientCapacity> queues_;
	};
}
