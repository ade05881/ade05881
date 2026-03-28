#include "process.h"

// Process class methods
Process::Process(ProcessDetails details, uint64_t current_time)
{
    int i;
    pid = details.pid;
    start_time = details.start_time;
    num_bursts = details.num_bursts;
    current_burst = 0;
    burst_times = new uint32_t[num_bursts];
    for (i = 0; i < num_bursts; i++)
    {
        burst_times[i] = details.burst_times[i];
    }
    priority = details.priority;
    state = (start_time == 0) ? State::Ready : State::NotStarted;
    if (state == State::Ready)
    {
        launch_time = current_time;
    }
    is_interrupted = false;
    core = -1;
    turn_time = 0;
    wait_time = 0;
    cpu_time = 0;
    total_time = 0;
    for (i = 0; i < num_bursts; i+=2)
    {
        total_time += burst_times[i];
    }
    remain_time = total_time;
    completion_time = 0;
    burst_start_time = current_time;
    current_burst_remaining = (state == State::Ready) ? burst_times[0] : 0;
    last_update_time = current_time;
}

Process::~Process()
{
    delete[] burst_times;
}

uint16_t Process::getPid() const
{
    return pid;
}

uint32_t Process::getStartTime() const
{
    return start_time;
}

uint8_t Process::getPriority() const
{
    return priority;
}

uint64_t Process::getBurstStartTime() const
{
    return burst_start_time;
}

Process::State Process::getState() const
{
    return state;
}

bool Process::isInterrupted() const
{
    return is_interrupted;
}

int8_t Process::getCpuCore() const
{
    return core;
}

double Process::getTurnaroundTime() const
{
    return (double)turn_time / 1000.0;
}

double Process::getWaitTime() const
{
    return (double)wait_time / 1000.0;
}

double Process::getCpuTime() const
{
    return (double)cpu_time / 1000.0;
}

double Process::getTotalRunTime() const
{
    return (double)total_time / 1000.0;
}

double Process::getRemainingTime() const
{
    return (double)remain_time / 1000.0;
}

void Process::setBurstStartTime(uint64_t current_time)
{
    burst_start_time = current_time;
}

void Process::setState(State new_state, uint64_t current_time)
{
    if (state == State::NotStarted && new_state == State::Ready)
    {
        launch_time = current_time;
        current_burst_remaining = burst_times[0];
    }
    if (new_state == State::Running)
    {
        current_burst_remaining = burst_times[current_burst];
        burst_start_time = current_time;
    }
    if (new_state == State::IO)
    {
        current_burst_remaining = burst_times[current_burst];
        burst_start_time = current_time;
    }
    state = new_state;
    last_update_time = current_time;
}

void Process::setCpuCore(int8_t core_num)
{
    core = core_num;
}

void Process::interrupt()
{
    is_interrupted = true;
}

void Process::interruptHandled()
{
    is_interrupted = false;
}

void Process::updateProcess(uint64_t current_time)
{
    uint64_t delta = current_time - last_update_time;
    last_update_time = current_time;

    if (state == State::NotStarted || state == State::Terminated)
    {
        return;
    }

    turn_time = current_time - launch_time;

    if (state == State::Ready)
    {
        wait_time += delta;
        return;
    }

    if (state == State::Running)
    {
        uint32_t used = (delta > current_burst_remaining) ? current_burst_remaining : (uint32_t)delta;
        cpu_time += used;
        remain_time -= used;
        current_burst_remaining -= used;
        burst_times[current_burst] = current_burst_remaining;

        if (current_burst_remaining == 0)
        {
            if (current_burst + 1 < num_bursts)
            {
                current_burst++;
                state = State::IO;
                current_burst_remaining = burst_times[current_burst];
                burst_start_time = current_time;
            }
            else
            {
                state = State::Terminated;
                completion_time = current_time;
                turn_time = current_time - launch_time;
            }
        }
        return;
    }

    if (state == State::IO)
    {
        uint32_t used = (delta > current_burst_remaining) ? current_burst_remaining : (uint32_t)delta;
        current_burst_remaining -= used;
        burst_times[current_burst] = current_burst_remaining;

        if (current_burst_remaining == 0)
        {
            current_burst++;
            state = State::Ready;
            current_burst_remaining = burst_times[current_burst];
        }
    }
}

int32_t Process::getTurnTimeMs() const
{
    return turn_time;
}

int32_t Process::getWaitTimeMs() const
{
    return wait_time;
}

int32_t Process::getCpuTimeMs() const
{
    return cpu_time;
}

int32_t Process::getRemainingTimeMs() const
{
    return remain_time;
}

uint64_t Process::getCompletionTime() const
{
    return completion_time;
}

void Process::updateBurstTime(int burst_idx, uint32_t new_time)
{
    burst_times[burst_idx] = new_time;
}
