# LINUX-SYSTEM-ADMINISTRATION-AND-PROCESS-MANAGEMENT-TOOLKIT
A menu-driven C++ application for Linux system administration and process management, featuring system monitoring, process inspection, file operations, process creation and execution, synchronization, and permission management using POSIX system calls.





# Linux System Administration and Process Management Toolkit

## Project Overview

The **Linux System Administration and Process Management Toolkit** is an integrated, menu-driven C++ application developed for Ubuntu Linux as an Operating Systems major project.

The application demonstrates important operating system concepts through direct POSIX system calls and Linux kernel interfaces without depending on external shell interpreters.

## Project Modules and Features

### 1. System Information and Monitoring
- Displays operating system and kernel information.
- Monitors CPU load, RAM usage, and storage capacity.
- Retrieves system information using native Linux APIs.

### 2. Process Monitoring and Management
- Scans running processes through the `/proc` filesystem.
- Displays PID, PPID, process state, and command names.
- Supports process searching and controlled signal delivery.

### 3. File and Directory Management
- Creates, reads, writes, deletes, and renames files.
- Creates and removes directories.
- Uses path validation to prevent directory traversal outside the working directory.

### 4. Process Creation Using fork()
- Demonstrates parent and child processes.
- Performs concurrent computational tasks.
- Demonstrates process synchronization using `waitpid()`.

### 5. Process Execution Using exec()
- Demonstrates `execl()`, `execv()`, and `execlp()`.
- Explains process image replacement.
- Handles execution failures.

### 6. Process Termination and Synchronization
- Demonstrates normal process termination.
- Explores orphan and zombie processes.
- Uses `wait()` and `waitpid()` to synchronize processes.

### 7. File Permissions Management
- Inspects file permissions using `stat()`.
- Modifies permissions using `chmod()`.
- Demonstrates octal and symbolic permission representations.

### 8. Advanced Features
- System health report generation.
- Automated file backup.
- Detailed process state inspection.
- Execution logging.
- Security permission analysis.
- Resource exhaustion warnings.
- Multiple child process management.
- Student File Processing System integration challenge.

## Technologies and Concepts

- **Programming Language:** C++
- **Operating System:** Ubuntu Linux
- **System Interface:** POSIX System Calls
- **Process Management:** fork(), exec(), waitpid(), kill()
- **File Management:** open(), read(), write(), close()
- **Process Inspection:** Linux `/proc` filesystem
- **Security:** Path validation and file permission management

## Compilation and Execution

Compile the project using:

```bash
g++ -Wall -Wextra -o toolkit main.cpp
```

Run the application:

```bash
./toolkit
```

## Project Team

| Name | Roll Number |
|---|---|
| Muhammad Adil Khan | 16281 |
| Hamza Momand | 17180 |
| M Umair Khan | 15048 |

## Academic Information

- **Course:** Operating Systems
- **University:** City University of Science & Information Technology
- **Department:** Department of Computer Science
- **Project Type:** Major Project Assignment

## Project Purpose

This project provides practical understanding of Linux system administration, process lifecycle management, system monitoring, low-level file operations, and operating system security through C++ programming.
