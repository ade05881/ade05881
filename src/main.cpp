#include <iostream>
#include <string>
#include <list>
#include <vector>
#include <chrono>
#include <thread>
#include <mutex>
#include <algorithm>
#include <sstream>
#include <ncurses.h>
#include "configreader.h"
#include "process.h"

typedef struct SchedulerData {
    std::mutex queue_mutex;
    ScheduleAlgorithm algorithm;
    uint32_t context_switch;
    uint32_t time_slice;
    uint8_t num_cores;
    std::list<Process*> ready_queue;
    std::vector<Process*> running_processes;
    bool all_terminated;
} SchedulerData;

void coreRunProcesses(uint8_t core_id, SchedulerData *data);
void printProcessOutput(std::vector<Process*>& processes);
std::string makeProgressString(double percent, uint32_t width);
uint64_t currentTime();
std::string processStateToString(Process::State state);
void enqueueReadyProcess(SchedulerData *data, Process *process);
void maybePreemptForPriority(SchedulerData *data, Process *process, uint64_t current_time);

int main(int argc, char *argv[])
{
    if (argc < 2)
    {
        std::cerr << "Error: must specify configuration file" << std::endl;
        exit(EXIT_FAILURE);
    }

    int i;
    SchedulerData *shared_data = new SchedulerData();
    std::vector<Process*> processes;

    SchedulerConfig *config = scr::readConfigFile(argv[1]);
    uint8_t num_cores = config->cores;

    shared_data->algorithm = config->algorithm;
    shared_data->context_switch = config->context_switch;
    shared_data->time_slice = config->time_slice;
    shared_data->num_cores = num_cores;
    shared_data->running_processes.assign(num_cores, NULL);
    shared_data->all_terminated = false;

    uint64_t start = currentTime();
    for (i = 0; i < config->num_processes; i++)
    {
        Process *p = new Process(config->processes[i], start);
        processes.push_back(p);
    }

    {
        std::lock_guard<std::mutex> lock(shared_data->queue_mutex);
        for (i = 0; i < config->num_processes; i++)
        {
            if (processes[i]->getState() == Process::State::Ready)
            {
                enqueueReadyProcess(shared_data, processes[i]);
            }
        }
    }

    scr::deleteConfig(config);

    std::thread *schedule_threads = new std::thread[num_cores];
    for (i = 0; i < num_cores; i++)
    {
        schedule_threads[i] = std::thread(coreRunProcesses, i, shared_data);
    }

    initscr();
    noecho();
    curs_set(0);

    while (true)
    {
        uint64_t current = currentTime();
        bool all_terminated = true;

        {
            std::lock_guard<std::mutex> lock(shared_data->queue_mutex);

            for (i = 0; i < (int)processes.size(); i++)
            {
                Process *p = processes[i];
                Process::State state = p->getState();

                if (state == Process::State::NotStarted)
                {
                    if (current - start >= (uint64_t)p->getStartTime())
                    {
                        p->setState(Process::State::Ready, current);
                        enqueueReadyProcess(shared_data, p);
                        maybePreemptForPriority(shared_data, p, current);
                    }
                }
                else if (state == Process::State::Ready)
                {
                    p->updateProcess(current);
                }
                else if (state == Process::State::IO)
                {
                    p->updateProcess(current);
                    if (p->getState() == Process::State::Ready)
                    {
                        enqueueReadyProcess(shared_data, p);
                        maybePreemptForPriority(shared_data, p, current);
                    }
                }

                if (p->getState() != Process::State::Terminated)
                {
                    all_terminated = false;
                }
            }

            shared_data->all_terminated = all_terminated;
            erase();
            printProcessOutput(processes);
        }

        if (all_terminated)
        {
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    for (i = 0; i < num_cores; i++)
    {
        schedule_threads[i].join();
    }

    erase();

    uint64_t total_elapsed_ms = 0;
    uint64_t total_cpu_time_ms = 0;
    double avg_turnaround = 0.0;
    double avg_wait = 0.0;
    std::vector<uint64_t> completion_times;

    for (i = 0; i < (int)processes.size(); i++)
    {
        Process *p = processes[i];
        total_cpu_time_ms += p->getCpuTimeMs();
        avg_turnaround += p->getTurnaroundTime();
        avg_wait += p->getWaitTime();
        completion_times.push_back(p->getCompletionTime() - start);
        if (p->getCompletionTime() > 0 && p->getCompletionTime() - start > total_elapsed_ms)
        {
            total_elapsed_ms = p->getCompletionTime() - start;
        }
    }

    std::sort(completion_times.begin(), completion_times.end());

    double total_elapsed_sec = (total_elapsed_ms > 0) ? (double) total_elapsed_ms / 1000.0 : 0.0;
    double cpu_util = 0.0;
    double throughput = 0.0;
    if (total_elapsed_ms > 0)
    {
        cpu_util = ((double) total_cpu_time_ms / ((double) total_elapsed_ms * num_cores)) * 100.0;
        throughput = (double) processes.size() / total_elapsed_sec;
    }

    int first_count = (int) completion_times.size() / 2;
    if (first_count == 0)
    {
        first_count = (int) completion_times.size();
    }
    int second_count = (int) completion_times.size() - first_count;

    double first_half_throughput = throughput;
    double second_half_throughput = throughput;

    if (!completion_times.empty())
    {
        double first_half_sec = (double) completion_times[first_count - 1] / 1000.0;
        if (first_half_sec > 0.0)
        {
            first_half_throughput = (double) first_count / first_half_sec;
        }

        if (second_count > 0)
        {
            double second_half_sec = (double) (completion_times.back() - completion_times[first_count - 1]) / 1000.0;
            if (second_half_sec > 0.0)
            {
                second_half_throughput = (double) second_count / second_half_sec;
            }
        }
    }

    avg_turnaround /= processes.size();
    avg_wait /= processes.size();

    std::ostringstream final_output;
    final_output.setf(std::ios::fixed);
    final_output.precision(2);
    final_output << "CPU utilization: " << cpu_util << "%\n";
    final_output << "Throughput: " << throughput << " processes/second\n";
    final_output << "Average for first 50%: " << first_half_throughput << " processes/second\n";
    final_output << "Average for second 50%: " << second_half_throughput << " processes/second\n";
    final_output << "Overall average: " << throughput << " processes/second\n";
    final_output << "Average turnaround time: " << avg_turnaround << " seconds\n";
    final_output << "Average waiting time: " << avg_wait << " seconds\n";

    printw("%s", final_output.str().c_str());
    refresh();

    for (i = 0; i < (int)processes.size(); i++)
    {
        delete processes[i];
    }
    delete[] schedule_threads;
    delete shared_data;

    endwin();
    std::cout << final_output.str();

    return 0;
}

void coreRunProcesses(uint8_t core_id, SchedulerData *shared_data)
{
    while (true)
    {
        Process *p = NULL;

        {
            std::lock_guard<std::mutex> lock(shared_data->queue_mutex);
            if (shared_data->all_terminated)
            {
                return;
            }

            if (!shared_data->ready_queue.empty())
            {
                p = shared_data->ready_queue.front();
                shared_data->ready_queue.pop_front();
            }
        }

        if (p == NULL)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(shared_data->context_switch));

        uint64_t run_start = currentTime();
        {
            std::lock_guard<std::mutex> lock(shared_data->queue_mutex);
            p->updateProcess(run_start);
            p->setCpuCore(core_id);
            p->setState(Process::State::Running, run_start);
            p->setBurstStartTime(run_start);
            shared_data->running_processes[core_id] = p;
        }

        while (true)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));

            bool still_running = false;
            {
                std::lock_guard<std::mutex> lock(shared_data->queue_mutex);
                uint64_t now = currentTime();

                if (p->getState() == Process::State::Running)
                {
                    p->updateProcess(now);

                    if (shared_data->algorithm == ScheduleAlgorithm::RR &&
                        p->getState() == Process::State::Running &&
                        now - run_start >= shared_data->time_slice)
                    {
                        p->interrupt();
                        p->setState(Process::State::Ready, now);
                    }
                }

                still_running = (p->getState() == Process::State::Running);
            }

            if (!still_running)
            {
                break;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(shared_data->context_switch));

        {
            std::lock_guard<std::mutex> lock(shared_data->queue_mutex);
            uint64_t now = currentTime();
            p->updateProcess(now);
            p->setCpuCore(-1);
            shared_data->running_processes[core_id] = NULL;

            if (p->getState() == Process::State::Ready)
            {
                enqueueReadyProcess(shared_data, p);
                p->interruptHandled();
            }
        }
    }
}

void printProcessOutput(std::vector<Process*>& processes)
{
    printw("|   PID | Priority |    State    | Core |               Progress               |\n");
    printw("+-------+----------+-------------+------+--------------------------------------+\n");
    for (int i = 0; i < (int)processes.size(); i++)
    {
        if (processes[i]->getState() != Process::State::NotStarted)
        {
            uint16_t pid = processes[i]->getPid();
            uint8_t priority = processes[i]->getPriority();
            std::string process_state = processStateToString(processes[i]->getState());
            int8_t core = processes[i]->getCpuCore();
            std::string cpu_core = (core >= 0) ? std::to_string(core) : "--";
            double total_time = processes[i]->getTotalRunTime();
            double completed_time = total_time - processes[i]->getRemainingTime();
            std::string progress = makeProgressString(completed_time / total_time, 36);
            printw("| %5u | %8u | %11s | %4s | %36s |\n", pid, priority,
                   process_state.c_str(), cpu_core.c_str(), progress.c_str());
        }
    }
    refresh();
}

std::string makeProgressString(double percent, uint32_t width)
{
    if (percent < 0.0)
    {
        percent = 0.0;
    }
    if (percent > 1.0)
    {
        percent = 1.0;
    }

    uint32_t n_chars = percent * width;
    std::string progress_bar(n_chars, '#');
    progress_bar.resize(width, ' ');
    return progress_bar;
}

uint64_t currentTime()
{
    uint64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::system_clock::now().time_since_epoch()).count();
    return ms;
}

std::string processStateToString(Process::State state)
{
    std::string str;
    switch (state)
    {
        case Process::State::NotStarted:
            str = "not started";
            break;
        case Process::State::Ready:
            str = "ready";
            break;
        case Process::State::Running:
            str = "running";
            break;
        case Process::State::IO:
            str = "i/o";
            break;
        case Process::State::Terminated:
            str = "terminated";
            break;
        default:
            str = "unknown";
            break;
    }
    return str;
}

void enqueueReadyProcess(SchedulerData *data, Process *process)
{
    if (process == NULL || process->getState() != Process::State::Ready)
    {
        return;
    }

    for (std::list<Process*>::iterator it = data->ready_queue.begin(); it != data->ready_queue.end(); ++it)
    {
        if (*it == process)
        {
            return;
        }
    }

    if (data->algorithm == ScheduleAlgorithm::FCFS || data->algorithm == ScheduleAlgorithm::RR)
    {
        data->ready_queue.push_back(process);
        return;
    }

    if (data->algorithm == ScheduleAlgorithm::SJF)
    {
        std::list<Process*>::iterator it = data->ready_queue.begin();
        while (it != data->ready_queue.end() &&
               (*it)->getRemainingTimeMs() <= process->getRemainingTimeMs())
        {
            ++it;
        }
        data->ready_queue.insert(it, process);
        return;
    }

    std::list<Process*>::iterator it = data->ready_queue.begin();
    while (it != data->ready_queue.end() &&
           ((*it)->getPriority() < process->getPriority() ||
           ((*it)->getPriority() == process->getPriority())))
    {
        ++it;
    }
    data->ready_queue.insert(it, process);
}

void maybePreemptForPriority(SchedulerData *data, Process *process, uint64_t current_time)
{
    if (data->algorithm != ScheduleAlgorithm::PP || process == NULL)
    {
        return;
    }

    Process *victim = NULL;
    for (int i = 0; i < (int)data->running_processes.size(); i++)
    {
        Process *running = data->running_processes[i];
        if (running != NULL &&
            running->getState() == Process::State::Running &&
            running->getPriority() > process->getPriority())
        {
            if (victim == NULL ||
                running->getPriority() > victim->getPriority() ||
                (running->getPriority() == victim->getPriority() &&
                 running->getBurstStartTime() > victim->getBurstStartTime()))
            {
                victim = running;
            }
        }
    }

    if (victim != NULL)
    {
        victim->updateProcess(current_time);
        victim->interrupt();
        victim->setState(Process::State::Ready, current_time);
    }
}
