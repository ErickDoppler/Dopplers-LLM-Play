@echo off
rem Hear the voice as it is now: double-click, also while training runs.
set PYTHONHOME=
set PYTHONPATH=
set PYTHON_HOME=
"%~dp0..\dist\trial-train\venv\Scripts\python.exe" -X utf8 -W ignore "%~dp0listen.py" %*
if errorlevel 1 pause
