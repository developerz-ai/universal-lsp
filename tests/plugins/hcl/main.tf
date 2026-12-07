terraform {
  required_version = ">= 1.5"
}

variable "region" {
  type    = string
  default = "eu-west-1"
}

locals {
  name_prefix = "app-${var.region}"
  tags = {
    Owner = "platform"
  }
}

provider "aws" {
  region = var.region
}

module "network" {
  source = "./modules/network"
  cidr   = "10.0.0.0/16"
}

data "aws_ami" "ubuntu" {
  most_recent = true
  owners      = ["099720109477"]
}

resource "aws_instance" "web" {
  ami           = data.aws_ami.ubuntu.id
  instance_type = "t3.micro"
  subnet_id     = module.network.subnet_id
  tags          = merge(local.tags, { Name = "${local.name_prefix}-web" })
}

output "web_ip" {
  value = aws_instance.web.public_ip
}
