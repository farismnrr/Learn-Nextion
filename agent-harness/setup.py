"""Setup for cli-anything-nextion — CLI harness for Nextion HMI displays."""

from setuptools import setup, find_namespace_packages

setup(
    name="cli-anything-nextion",
    version="1.0.0",
    description="CLI-Anything harness for Nextion HMI displays and Nextion Editor projects",
    url="https://github.com/HKUDS/CLI-Anything",
    packages=find_namespace_packages(include=["cli_anything.*"]),
    python_requires=">=3.10",
    install_requires=[
        "click>=8.0.0",
        "prompt-toolkit>=3.0.0",
        "pyserial>=3.5",
    ],
    extras_require={"dev": ["pytest>=7.0.0"]},
    entry_points={
        "console_scripts": [
            "cli-anything-nextion=cli_anything.nextion.nextion_cli:main",
        ],
    },
    package_data={"cli_anything.nextion": ["skills/*.md", "README.md"]},
    include_package_data=True,
    zip_safe=False,
)
